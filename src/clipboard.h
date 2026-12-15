#pragma once
// Rich clipboard for the editor app (Cut, Copy, Paste, Paste Without Formatting).
//
// Copy / Cut serializes the active selection (inline range, multi-block slice, node selection, or
// multi-cell table selection) simultaneously as:
//   - application/x-inkwell-slice  (lossless internal JSON slice for full round-trip)
//   - text/html                    (semantic HTML via format::slice_to_html)
//   - text/plain                   (TSV for CellSelection, else format::fragment_to_text)
//
// Paste prioritizes:
//   1. Internal rich slice (application/x-inkwell-slice)
//   2. Valid http(s)/mailto URL pasted over a non-empty inline text selection -> link mark wrap
//   3. Clipboard raster image payload (PNG/JPEG) when no richer text accompanies it
//   4. External HTML (CF_HTML / text/html)
//   5. Tab-separated tabular text pasted inside a table
//   6. External Markdown text (looks_like_markdown)
//   7. Clipboard file list (local images / attachments, rejecting UNC paths)
//   8. Plain text fallback (normalizing line endings into paragraphs, or literal lines in code)
//
// Security: every pasted slice passes through clipboard_sanitize_slice, which rejects javascript:,
// vbscript:, file:, non-raster/SVG data: URIs, control characters, and literal or percent-encoded
// UNC paths (\\host\share, //host/share) on link.href, image.src, and attachment.href. Never
// triggers network I/O on paste.
#include "format/html.h"
#include "format/json.h"
#include "model/serialize.h"

namespace editor_app {

inline constexpr Str kInkwellSliceMime = "application/x-inkwell-slice";
inline constexpr usize kMaxClipboardImageBytes = 32u * 1024u * 1024u;
inline constexpr usize kMaxInlineClipboardDataImageBytes = 4u * 1024u * 1024u;
inline constexpr usize kMaxClipboardDataUriLen = 8u * 1024u * 1024u;

enum class ClipboardAct : u8 { Copy, Cut, Paste, PastePlainText };

// ---------------------------------------------------------------------------------------------
// Strict URL & media sanitization for pasted content

inline bool clipboard_has_ascii_space(Str s) {
  for (usize i = 0; i < s.len(); ++i) {
    if (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') return true;
  }
  return false;
}

inline bool clipboard_is_safe_link_href(Str raw, String* clean_out = nullptr) {
  const Str s = media_trim_ascii(raw);
  if (!s.len() || s.len() > 4096 || media_has_control_chars(s) || clipboard_has_ascii_space(s)) return false;
  if (media_is_unc_or_decoded(s)) return false;
  if (media_has_scheme_prefix(s) || media_has_url_scheme(s)) {
    const bool ok_scheme = media_starts_with_ci(s, "http://") || media_starts_with_ci(s, "https://") ||
                           media_starts_with_ci(s, "mailto:") || media_starts_with_ci(s, "tel:") ||
                           media_starts_with_ci(s, "sms:");
    if (!ok_scheme) return false;
    if (media_starts_with_ci(s, "http://") || media_starts_with_ci(s, "https://")) {
      const usize off = media_starts_with_ci(s, "https://") ? 8 : 7;
      if (off >= s.len() || media_is_sep(s[off])) return false;
    } else {
      const isize colon = find(s, ':');
      if (colon < 0 || (usize)colon + 1 >= s.len()) return false;
    }
  } else {
    if (media_is_windows_drive(s)) return false;
  }
  if (clean_out) {
    clean_out->clear();
    clean_out->append(s);
  }
  return true;
}

inline bool clipboard_is_safe_image_src(Str raw, String* clean_out = nullptr) {
  const Str s = media_trim_ascii(raw);
  if (!s.len() || media_has_control_chars(s) || media_is_unc_or_decoded(s)) return false;
  const bool is_data = media_is_safe_data_image_uri(s);
  if (is_data) {
    if (s.len() > kMaxClipboardDataUriLen || clipboard_has_ascii_space(s)) return false;
  } else {
    if (s.len() > 4096) return false;
    if (media_is_remote_http_url(s) && clipboard_has_ascii_space(s)) return false;
  }
  if (!media_is_safe_export_url(s, true)) return false;
  if (clean_out) {
    clean_out->clear();
    clean_out->append(s);
  }
  return true;
}

inline bool clipboard_is_safe_attachment_href(Str raw, String* clean_out = nullptr) {
  const Str s = media_trim_ascii(raw);
  if (!s.len() || s.len() > 4096 || media_has_control_chars(s) || media_is_unc_or_decoded(s)) return false;
  if (!media_is_safe_export_url(s, false)) return false;
  return media_validate_insert_src(s, clean_out);
}

inline model::MarkSetRef clipboard_sanitize_marks(const model::MarkSet* marks, bool* changed_out) {
  if (!marks || !marks->count) return model::MarkSetRef(marks);
  Array<model::MarkRef> kept;
  kept.reserve(marks->count);
  bool changed = false;
  for (u32 i = 0; i < marks->count; ++i) {
    const model::Mark* m = marks->items()[i];
    if (m->type->name == "link") {
      const model::Value& hv = m->attr("href");
      const Str raw = hv.is_string() ? hv.str() : Str();
      String clean;
      if (!clipboard_is_safe_link_href(raw, &clean)) {
        changed = true;
        continue;
      }
      if (clean.str() != raw) {
        Array<model::AttrInit> inits;
        inits.reserve((u32)m->type->attrs.len);
        for (const model::AttrDef& d : m->type->attrs) {
          if (d.name == "href") inits.push({d.name, model::Value::string(clean.str())});
          else inits.push({d.name, m->attr(d.name)});
        }
        model::AttrsRef attrs = m->type->compute_attrs(inits.slice());
        model::MarkRef rebuilt = attrs ? m->type->create(attrs.get()) : model::MarkRef();
        if (rebuilt) kept.push(move(rebuilt));
        changed = true;
        continue;
      }
    }
    kept.push(model::MarkRef(m));
  }
  if (!changed) return model::MarkSetRef(marks);
  if (changed_out) *changed_out = true;
  if (!kept.len) return model::MarkSetRef();
  Array<const model::Mark*> raw_marks;
  raw_marks.reserve(kept.len);
  for (const model::MarkRef& r : kept) raw_marks.push(r.get());
  return model::mark_set_from(raw_marks.slice());
}

inline model::NodeRef clipboard_sanitize_node(const model::Node* node, bool* changed_out);

inline model::Fragment clipboard_sanitize_fragment(const model::Fragment& frag, bool* changed_out) {
  if (!frag.child_count()) return frag;
  Array<model::NodeRef> out_nodes;
  out_nodes.reserve((u32)frag.child_count());
  bool changed = false;
  for (i32 i = 0; i < frag.child_count(); ++i) {
    bool child_changed = false;
    model::NodeRef clean = clipboard_sanitize_node(frag.child(i), &child_changed);
    if (child_changed) changed = true;
    if (!clean) {
      changed = true;
      continue;
    }
    out_nodes.push(move(clean));
  }
  if (!changed) return frag;
  if (changed_out) *changed_out = true;
  if (!out_nodes.len) return model::Fragment();
  Array<const model::Node*> raw;
  raw.reserve(out_nodes.len);
  for (const model::NodeRef& n : out_nodes) raw.push(n.get());
  return model::Fragment::from_array(raw.slice());
}

inline model::NodeRef clipboard_sanitize_node(const model::Node* node, bool* changed_out) {
  if (!node) return model::NodeRef();
  bool marks_changed = false;
  model::MarkSetRef marks = clipboard_sanitize_marks(node->marks, &marks_changed);

  if (node->is_text()) {
    if (!marks_changed) return model::NodeRef(node);
    if (changed_out) *changed_out = true;
    return model::text_node(node->type->schema, node->text(), marks.get());
  }

  if (node->type->name == "image") {
    const model::Value& sv = node->attr("src");
    const Str raw_src = sv.is_string() ? sv.str() : Str();
    String clean_src;
    if (!clipboard_is_safe_image_src(raw_src, &clean_src)) {
      if (changed_out) *changed_out = true;
      return model::NodeRef();
    }
    const model::Value& av = node->attr("alt");
    const Str raw_alt = av.is_string() ? av.str() : Str();
    String clean_alt;
    media_sanitize_inline(raw_alt, clean_alt);
    const model::Value& tv = node->attr("title");
    const Str raw_title = tv.is_string() ? tv.str() : Str();
    String clean_title;
    media_sanitize_inline(raw_title, clean_title);
    const bool attr_changed = clean_src.str() != raw_src || clean_alt.str() != raw_alt || clean_title.str() != raw_title;
    if (!marks_changed && !attr_changed) return model::NodeRef(node);
    if (changed_out) *changed_out = true;
    model::AttrsRef attrs(node->attrs());
    if (clean_src.str() != raw_src) attrs = node->type->with_attr(attrs.get(), "src", model::Value::string(clean_src.str()));
    if (attrs && clean_alt.str() != raw_alt && node->type->attr_index("alt") >= 0)
      attrs = node->type->with_attr(attrs.get(), "alt", model::Value::string(clean_alt.str()));
    if (attrs && clean_title.str() != raw_title && node->type->attr_index("title") >= 0)
      attrs = node->type->with_attr(attrs.get(), "title", model::Value::string(clean_title.str()));
    return attrs ? node->type->create(attrs.get(), nullptr, marks.get()) : model::NodeRef();
  }

  if (node->type->name == "attachment") {
    const model::Value& hv = node->attr("href");
    const Str raw_href = hv.is_string() ? hv.str() : Str();
    String clean_href;
    if (!clipboard_is_safe_attachment_href(raw_href, &clean_href)) {
      if (changed_out) *changed_out = true;
      return model::NodeRef();
    }
    const model::Value& nv = node->attr("name");
    const Str raw_name = nv.is_string() ? nv.str() : Str();
    String clean_name;
    media_sanitize_inline(raw_name, clean_name);
    const bool attr_changed = clean_href.str() != raw_href || clean_name.str() != raw_name;
    if (!marks_changed && !attr_changed) return model::NodeRef(node);
    if (changed_out) *changed_out = true;
    model::AttrsRef attrs(node->attrs());
    if (clean_href.str() != raw_href)
      attrs = node->type->with_attr(attrs.get(), "href", model::Value::string(clean_href.str()));
    if (attrs && clean_name.str() != raw_name && node->type->attr_index("name") >= 0)
      attrs = node->type->with_attr(attrs.get(), "name", model::Value::string(clean_name.str()));
    return attrs ? node->type->create(attrs.get(), nullptr, marks.get()) : model::NodeRef();
  }

  if (node->is_leaf()) {
    if (!marks_changed) return model::NodeRef(node);
    if (changed_out) *changed_out = true;
    return node->type->create(node->attrs(), nullptr, marks.get());
  }

  bool kids_changed = false;
  model::Fragment clean_kids = clipboard_sanitize_fragment(node->content(), &kids_changed);
  if (!marks_changed && !kids_changed) return model::NodeRef(node);
  if (changed_out) *changed_out = true;

  if (node->type->valid_content(clean_kids)) {
    return node->type->create(node->attrs(), &clean_kids, marks.get());
  }
  if (!clean_kids.child_count()) {
    // Keep table cells intact so grid columns never shift when an unsafe inner media block is removed.
    if (node->type->name == "table_cell" || node->type->name == "table_header")
      return node->type->create_and_fill(node->attrs(), nullptr, marks.get());
    return model::NodeRef();
  }
  return node->type->create_and_fill(node->attrs(), &clean_kids, marks.get());
}

inline i32 clipboard_max_open_depth(const model::Fragment& frag, bool at_start) {
  i32 depth = 0;
  const model::Fragment* cur = &frag;
  while (cur->child_count()) {
    const model::Node* n = at_start ? cur->first_child() : cur->last_child();
    if (!n || n->is_leaf()) break;
    ++depth;
    cur = &n->content();
  }
  return depth;
}

inline model::DocSlice clipboard_sanitize_slice(const model::DocSlice& slice) {
  if (!slice.content.child_count()) return model::DocSlice();
  bool changed = false;
  model::Fragment clean = clipboard_sanitize_fragment(slice.content, &changed);
  if (!clean.child_count()) return model::DocSlice();
  const i32 max_os = clipboard_max_open_depth(clean, true);
  const i32 max_oe = clipboard_max_open_depth(clean, false);
  return model::DocSlice{clean, min(slice.open_start, max_os), min(slice.open_end, max_oe)};
}

// ---------------------------------------------------------------------------------------------
// Image payload helpers (PNG/JPEG magic validation, Base64 encoding, local asset storage)

inline bool clipboard_detect_image_format(Slice<const u8> bytes, Str* ext_out, Str* mime_out) {
  if (bytes.len < 8 || bytes.len > kMaxClipboardImageBytes) return false;
  static constexpr u8 kPngSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
  bool is_png = true;
  for (usize i = 0; i < 8; ++i) {
    if (bytes[i] != kPngSig[i]) {
      is_png = false;
      break;
    }
  }
  if (is_png) {
    if (ext_out) *ext_out = ".png";
    if (mime_out) *mime_out = "image/png";
    return true;
  }
  if (bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
    if (ext_out) *ext_out = ".jpg";
    if (mime_out) *mime_out = "image/jpeg";
    return true;
  }
  return false;
}

inline void clipboard_encode_base64(Slice<const u8> bytes, String& out) {
  static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  out.buf.reserve(out.len() + ((bytes.len + 2) / 3) * 4 + 1);
  usize i = 0;
  while (i + 3 <= bytes.len) {
    const u32 v = ((u32)bytes[i] << 16) | ((u32)bytes[i + 1] << 8) | (u32)bytes[i + 2];
    out.append(kB64[(v >> 18) & 0x3F]);
    out.append(kB64[(v >> 12) & 0x3F]);
    out.append(kB64[(v >> 6) & 0x3F]);
    out.append(kB64[v & 0x3F]);
    i += 3;
  }
  const usize rem = bytes.len - i;
  if (rem == 1) {
    const u32 v = (u32)bytes[i] << 16;
    out.append(kB64[(v >> 18) & 0x3F]);
    out.append(kB64[(v >> 12) & 0x3F]);
    out.append('=');
    out.append('=');
  } else if (rem == 2) {
    const u32 v = ((u32)bytes[i] << 16) | ((u32)bytes[i + 1] << 8);
    out.append(kB64[(v >> 18) & 0x3F]);
    out.append(kB64[(v >> 12) & 0x3F]);
    out.append(kB64[(v >> 6) & 0x3F]);
    out.append('=');
  }
}

inline bool clipboard_store_pasted_image(App* app, Slice<const u8> bytes, Str ext, Str mime, String* stored_out) {
  if (!app || !stored_out) return false;
  stored_out->clear();
  if (app->host.save_pasted_image) {
    if (app->host.save_pasted_image(bytes, stored_out) && stored_out->len()) return true;
    stored_out->clear();
  }
  const Str dir = doc_dir(app);
  if (dir.len() && !media_is_unc_or_decoded(dir)) {
    const u64 h = hash_bytes(bytes.data, bytes.len);
    String rel;
    rel.appendf("assets/pasted-%016llx%.*s", (unsigned long long)h, (int)ext.len(), ext.ptr);
    String assets_dir;
    assets_dir.append(dir);
    if (!media_is_sep(dir[dir.len() - 1])) assets_dir.append(fs::kSeparator);
    assets_dir.append("assets");
    if (dir_create(assets_dir.str())) {
      String full_path;
      full_path.append(assets_dir.str());
      full_path.append(fs::kSeparator);
      full_path.appendf("pasted-%016llx%.*s", (unsigned long long)h, (int)ext.len(), ext.ptr);
      if (fs::write_file(full_path.str(), bytes)) {
        *stored_out = move(rel);
        return true;
      }
    }
  }
  if (bytes.len <= kMaxInlineClipboardDataImageBytes) {
    stored_out->append("data:");
    stored_out->append(mime);
    stored_out->append(";base64,");
    clipboard_encode_base64(bytes, *stored_out);
    return true;
  }
  app->status.clear();
  app->status.append("Save the document first to paste images larger than 4 MB");
  bump(app);
  return false;
}

// ---------------------------------------------------------------------------------------------
// Plain-text normalization, URL-over-selection wrapping, and clipboard probes

inline bool clipboard_has_selection(const model::EditorState& state) {
  return !state.selection.empty() || model::is_cell_selection(state.selection);
}

inline bool clipboard_can_edit(App* app, const model::ViewLike* view) {
  if (!app || app->read_only.len() || app->loading || app->exporting) return false;
  if (view && (!view->editable || view->composing)) return false;
  if (app->ed.view() && app->ed.view()->composing) return false;
  return true;
}

inline bool clipboard_can_paste(App* app, bool plain_only) {
  if (!app) return false;
  if (app->host.clipboard_formats) {
    const u32 fmts = app->host.clipboard_formats();
    if (plain_only) return (fmts & (pf::FormatText | pf::FormatHtml)) != 0;
    if ((fmts & (pf::FormatText | pf::FormatHtml | pf::FormatPng | pf::FormatFiles)) != 0) return true;
    return app->host.clipboard_has && app->host.clipboard_has(kInkwellSliceMime);
  }
  return (bool)app->host.clipboard_read;
}

inline void clipboard_normalize_newlines(Str text, String& out) {
  out.clear();
  out.buf.reserve(text.len() + 1);
  for (usize i = 0; i < text.len(); ++i) {
    if (text[i] == '\r') {
      out.append('\n');
      if (i + 1 < text.len() && text[i + 1] == '\n') ++i;
    } else {
      out.append(text[i]);
    }
  }
}

inline bool clipboard_insert_plain_text(const model::EditorState& state, Str raw_text, bool inherit_marks,
                                        model::Transaction* out) {
  if (!raw_text.len() || !out) return false;
  String norm;
  clipboard_normalize_newlines(raw_text, norm);
  if (!norm.len()) return false;
  const model::Schema* schema = state.schema();
  model::Transaction tr = state.tr();
  const bool in_code = state.selection.from_pos().parent()->type->code;
  if (in_code || find(norm.str(), '\n') < 0) {
    model::NodeRef t = model::text_node(schema, norm.str());
    tr.replace_selection_with(t.get(), inherit_marks && !in_code);
    if (!inherit_marks) tr.clear_stored_marks();
  } else {
    const model::NodeType* para = schema->node_type("paragraph");
    if (!para) para = model::default_block_at(schema->top_node_type->content_match);
    if (!para) return false;
    Array<model::NodeRef> blocks;
    Str rest = norm.str();
    for (;;) {
      const isize nl = find(rest, '\n');
      const Str line = nl < 0 ? rest : sub(rest, 0, (usize)nl);
      if (line.len()) {
        model::NodeRef t = model::text_node(schema, line);
        blocks.push(para->create_with(nullptr, t.get()));
      } else {
        blocks.push(para->create());
      }
      if (nl < 0) break;
      rest = sub(rest, (usize)nl + 1);
    }
    Array<const model::Node*> raw;
    raw.reserve(blocks.len);
    for (const model::NodeRef& b : blocks) raw.push(b.get());
    const model::DocSlice slice{model::Fragment::from_array(raw.slice()), 1, 1};
    tr.replace_selection(slice);
    if (!inherit_marks) tr.clear_stored_marks();
  }
  if (!tr.doc_changed()) return false;
  tr.scroll_into_view();
  tr.set_meta_ptr(&model::kMetaUiEvent, "paste");
  model::close_history(tr);
  *out = move(tr);
  return true;
}

// Wraps a non-empty inline text selection with a link mark when pasting a valid http(s)/mailto URL.
// Skips code blocks, cell/node selections, and selections containing no eligible inline text.
inline bool clipboard_try_paste_url_on_selection(const model::EditorState& state, Str url, model::Transaction* out) {
  if (!out) return false;
  const model::Selection& sel = state.selection;
  if (sel.empty() || sel.is_node() || model::is_cell_selection(sel)) return false;
  const model::MarkType* link_type = state.schema()->mark_type("link");
  if (!link_type) return false;
  if (sel.from_pos().parent()->type->code) return false;

  String clean_url;
  if (!validate_external_url(url, &clean_url)) return false;

  const model::AttrInit init[] = {{"href", model::Value::string(clean_url.str())}};
  model::AttrsRef attrs = link_type->compute_attrs({init, 1});
  model::MarkRef mark = attrs ? link_type->create(attrs.get()) : model::MarkRef();
  if (!mark) return false;

  const i32 from = sel.from();
  const i32 to = sel.to();
  struct Span {
    i32 a;
    i32 b;
  };
  Array<Span> spans;
  state.doc->nodes_between(from, to, [&](const model::Node* node, i32 pos, const model::Node*, i32) {
    if (node->is_textblock()) {
      if (node->type->code || !node->type->allows_mark_type(link_type)) return false;
      const i32 seg_a = max(from, pos + 1);
      const i32 seg_b = min(to, pos + node->node_size() - 1);
      if (seg_b > seg_a) {
        bool has_text = false;
        state.doc->nodes_between(seg_a, seg_b, [&](const model::Node* inner, i32, const model::Node*, i32) {
          if (inner->is_text()) has_text = true;
          return !has_text;
        });
        if (has_text) spans.push({seg_a, seg_b});
      }
      return false;
    }
    return true;
  });
  if (!spans.len) return false;

  model::Transaction tr = state.tr();
  for (const Span& sp : spans) tr.add_mark(sp.a, sp.b, mark.get());
  if (!tr.doc_changed()) return false;
  tr.scroll_into_view();
  tr.set_meta_ptr(&model::kMetaUiEvent, "paste");
  model::close_history(tr);
  *out = move(tr);
  return true;
}

inline bool clipboard_apply_slice(const model::EditorState& state, const model::DocSlice& slice,
                                  model::Transaction* out) {
  if (!slice.content.child_count() || !out) return false;
  if (model::table_paste(state, slice, out)) {
    model::close_history(*out);
    return true;
  }
  model::Transaction tr = state.tr();
  tr.replace_selection(slice);
  if (!tr.doc_changed()) return false;
  tr.scroll_into_view();
  tr.set_meta_ptr(&model::kMetaUiEvent, "paste");
  model::close_history(tr);
  *out = move(tr);
  return true;
}

// ---------------------------------------------------------------------------------------------
// Copy, Cut, Paste, Paste Without Formatting

inline bool clipboard_copy_or_cut(App* app, const model::EditorState& state, const model::DispatchFn* dispatch,
                                  model::ViewLike* view, bool is_cut) {
  if (!app) return false;
  if (is_cut && !clipboard_can_edit(app, view)) return false;
  if (!is_cut && ((view && view->composing) || (app->ed.view() && app->ed.view()->composing))) return false;
  if (!clipboard_has_selection(state)) return false;
  if (!dispatch) return true;

  const model::Selection& sel = state.selection;
  const model::DocSlice slice = sel.content();
  if (!slice.content.child_count()) return false;

  String slice_json;
  {
    json::Writer w{&slice_json};
    model::slice_to_json(w, slice);
  }
  String html;
  format::slice_to_html(html, slice, state.schema());
  String text;
  if (model::is_cell_selection(sel)) {
    text = model::table_text(slice);
  } else {
    format::fragment_to_text(text, slice.content);
  }

  bool wrote = false;
  if (app->host.clipboard_write) {
    pf::CustomData custom = {kInkwellSliceMime, {(const u8*)slice_json.c_str(), slice_json.len()}};
    pf::TransferData data;
    data.text = text.str();
    data.html = html.str();
    data.custom = {&custom, 1};
    wrote = app->host.clipboard_write(data);
  } else if (app->host.copy_text) {
    wrote = app->host.copy_text(text.str());
  }
  if (!wrote) return false;

  if (is_cut) {
    model::Transaction tr = state.tr();
    tr.delete_selection();
    tr.scroll_into_view();
    tr.set_meta_ptr(&model::kMetaUiEvent, "cut");
    model::close_history(tr);
    (*dispatch)(tr);
  }
  return true;
}

inline bool clipboard_paste_files(App* app, const model::EditorState& state, Slice<const Str> files,
                                  const model::DispatchFn* dispatch) {
  if (!app || !files.len || !dispatch) return false;
  const model::Schema* schema = state.schema();
  if (state.selection.from_pos().parent()->type->code) return false;
  if (!schema->node_type("image") && !schema->node_type("attachment")) return false;
  Array<model::NodeRef> nodes;
  for (const Str& path : files) {
    if (!path.len() || media_is_unc_or_decoded(path)) continue;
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
  if (!nodes.len) return false;
  Array<const model::Node*> raw;
  raw.reserve(nodes.len);
  for (const model::NodeRef& n : nodes) raw.push(n.get());
  const model::DocSlice slice{model::Fragment::from_array(raw.slice()), 0, 0};
  model::Transaction tr = state.tr();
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
  tr.set_meta_ptr(&model::kMetaUiEvent, "paste");
  model::close_history(tr);
  (*dispatch)(tr);
  return true;
}

// True when slice is a single plain-text inline slice (with no non-text nodes or non-link marks)
// whose text matches expected_text. Lets copying a bare URL inside the editor and pasting over
// selected text wrap that selection in a link mark just like pasting a URL from a browser.
inline bool clipboard_slice_is_plain_url(const model::DocSlice& slice, Str expected_url) {
  if (slice.content.child_count() != 1) return false;
  const model::Node* first = slice.content.first_child();
  if (!first || !first->is_textblock()) return false;
  String txt;
  bool ok = true;
  first->content().for_each([&](const model::Node* child, i32, i32) {
    if (!child->is_text()) {
      ok = false;
      return;
    }
    const model::MarkSet* ms = child->marks;
    if (ms && ms->count) {
      for (u32 i = 0; i < ms->count; ++i) {
        if (ms->items()[i]->type->name != "link") {
          ok = false;
          return;
        }
      }
    }
    txt.append(child->text());
  });
  return ok && media_trim_ascii(txt.str()) == expected_url;
}

inline bool clipboard_slice_has_content(const model::DocSlice& slice) {
  bool any = false;
  slice.content.for_each([&](const model::Node* n, i32, i32) {
    if (n->is_leaf()) {
      any = true;
      return;
    }
    if (n->content().size() > 0) any = true;
  });
  return any;
}

inline bool clipboard_paste(App* app, const model::EditorState& state, const model::DispatchFn* dispatch,
                            model::ViewLike* view, bool plain_only) {
  if (!clipboard_can_edit(app, view)) return false;
  if (!clipboard_can_paste(app, plain_only)) return false;
  if (!dispatch) return true;
  if (!app->host.clipboard_read) return false;

  ArenaScope clip_scope(scratch());
  Arena& arena = scratch();
  pf::TransferData data{};
  const Str want_custom[] = {kInkwellSliceMime};
  const u32 formats = plain_only ? (pf::FormatText | pf::FormatHtml) : pf::FormatAll;
  const Slice<const Str> custom_req = plain_only ? Slice<const Str>{} : Slice<const Str>{want_custom, 1};
  if (!app->host.clipboard_read(arena, formats, custom_req, &data)) return false;

  const model::Schema* schema = state.schema();
  const bool in_code = state.selection.from_pos().parent()->type->code;

  // Paste Without Formatting (Mod+Shift+V): strip all marks and HTML, insert unmarked plain text.
  if (plain_only) {
    Str plain = data.text;
    String html_fallback;
    if (!plain.len() && data.html.len()) {
      const model::DocSlice parsed = format::parse_html_slice(data.html, schema);
      format::fragment_to_text(html_fallback, parsed.content);
      plain = html_fallback.str();
    }
    model::Transaction tr;
    if (!clipboard_insert_plain_text(state, plain, false, &tr)) return false;
    (*dispatch)(tr);
    return true;
  }

  // Parse internal lossless rich slice if present.
  Str internal_json;
  for (const pf::CustomData& c : data.custom) {
    if (c.type == kInkwellSliceMime && c.bytes.len) {
      internal_json = Str{(const char*)c.bytes.data, c.bytes.len};
      break;
    }
  }
  bool has_internal = false;
  model::DocSlice internal_clean;
  if (internal_json.len()) {
    ArenaScope json_scope(scratch());
    json::Value jv;
    model::DocSlice parsed;
    if (json::parse(internal_json, scratch(), &jv) && model::slice_from_json(schema, jv, &parsed)) {
      internal_clean = clipboard_sanitize_slice(parsed);
      has_internal = true;
    }
  }

  // 1. Valid http(s)/mailto URL pasted over a non-empty inline text selection -> link mark wrap.
  const Str trimmed_text = media_trim_ascii(data.text);
  if (trimmed_text.len() && !state.selection.empty() && !state.selection.is_node() &&
      !model::is_cell_selection(state.selection) && !in_code) {
    bool allow_url_wrap = true;
    if (has_internal) {
      allow_url_wrap = clipboard_slice_is_plain_url(internal_clean, trimmed_text);
    } else if (data.html.len()) {
      const model::DocSlice hp = format::parse_html_slice(data.html, schema);
      String ht;
      format::fragment_to_text(ht, hp.content);
      allow_url_wrap = media_trim_ascii(ht.str()) == trimmed_text;
    }
    model::Transaction tr;
    if (allow_url_wrap && clipboard_try_paste_url_on_selection(state, trimmed_text, &tr)) {
      (*dispatch)(tr);
      return true;
    }
  }

  // 2. Internal lossless rich slice (application/x-inkwell-slice).
  if (has_internal) {
    if (!clipboard_slice_has_content(internal_clean)) return false;
    if (in_code) {
      String code_text;
      if (data.text.len()) code_text.append(data.text);
      else format::fragment_to_text(code_text, internal_clean.content);
      model::Transaction tr;
      if (clipboard_insert_plain_text(state, code_text.str(), false, &tr)) {
        (*dispatch)(tr);
        return true;
      }
      return false;
    }
    model::Transaction tr;
    if (clipboard_apply_slice(state, internal_clean, &tr)) {
      (*dispatch)(tr);
      return true;
    }
    return false;
  }

  // 3. Clipboard file list (local images / attachments). Checked before raster PNG and plain text
  // because macOS Finder and Linux file managers populate data.files alongside data.text (filename)
  // and sometimes data.png (file icon). Falls through if inside a code block or all files fail.
  if (data.files.len && !data.html.len() && !in_code) {
    if (clipboard_paste_files(app, state, data.files, dispatch)) return true;
  }

  // 4. Clipboard raster image payload (PNG/JPEG) when no non-empty text accompanies it.
  if (data.png.len && !trimmed_text.len() && !in_code && schema->node_type("image")) {
    Str ext;
    Str mime;
    if (clipboard_detect_image_format(data.png, &ext, &mime)) {
      String stored;
      String clean_src;
      if (clipboard_store_pasted_image(app, data.png, ext, mime, &stored) &&
          clipboard_is_safe_image_src(stored.str(), &clean_src)) {
        model::NodeRef img = make_image_node(schema, clean_src.str(), "Pasted image", "");
        if (img) {
          const model::Node* raw[] = {img.get()};
          const model::DocSlice slice{model::Fragment::from_array({raw, 1}), 0, 0};
          model::Transaction tr = state.tr();
          tr.replace_selection(slice);
          if (tr.doc_changed()) {
            const model::Selection sel = tr.selection();
            if (sel.is_node() && sel.node() && sel.node()->type->name == "image") {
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
            tr.set_meta_ptr(&model::kMetaUiEvent, "paste");
            model::close_history(tr);
            (*dispatch)(tr);
            return true;
          }
        }
      }
      return false;
    }
  }

  // 4. External HTML (CF_HTML / text/html).
  if (data.html.len()) {
    const model::DocSlice parsed = format::parse_html_slice(data.html, schema);
    const model::DocSlice clean = clipboard_sanitize_slice(parsed);
    if (in_code) {
      String code_text;
      if (data.text.len()) code_text.append(data.text);
      else format::fragment_to_text(code_text, clean.content);
      model::Transaction tr;
      if (clipboard_insert_plain_text(state, code_text.str(), false, &tr)) {
        (*dispatch)(tr);
        return true;
      }
      return false;
    }
    if (clipboard_slice_has_content(clean)) {
      model::Transaction tr;
      if (clipboard_apply_slice(state, clean, &tr)) {
        (*dispatch)(tr);
        return true;
      }
    }
    if (!data.text.len() || (clipboard_slice_has_content(parsed) && !clipboard_slice_has_content(clean))) return false;
  }

  // 5. Tab-separated tabular text pasted inside a table.
  if (data.text.len() && !in_code && find(data.text, '\t') >= 0) {
    const model::ResolvedPos table_ctx = model::is_cell_selection(state.selection)
                                             ? model::resolve(state.doc.get(), state.selection.anchor() + 1)
                                             : state.selection.from_pos();
    model::DocSlice tsv;
    if (model::table_from_text(data.text, table_ctx, &tsv)) {
      const model::DocSlice clean = clipboard_sanitize_slice(tsv);
      model::Transaction tr;
      if (clipboard_apply_slice(state, clean, &tr)) {
        (*dispatch)(tr);
        return true;
      }
    }
  }

  // 6. External Markdown text (when not inside a code block).
  if (data.text.len() && !in_code && state.config && format::looks_like_markdown(state.config.get(), data.text)) {
    const model::DocSlice parsed = format::markdown_to_slice(state.config.get(), data.text);
    const model::DocSlice clean = clipboard_sanitize_slice(parsed);
    if (clipboard_slice_has_content(clean)) {
      model::Transaction tr;
      if (clipboard_apply_slice(state, clean, &tr)) {
        (*dispatch)(tr);
        return true;
      }
    }
    if (clipboard_slice_has_content(parsed) && !clipboard_slice_has_content(clean)) return false;
  }

  // 7. Plain text fallback.
  if (data.text.len()) {
    model::Transaction tr;
    if (clipboard_insert_plain_text(state, data.text, true, &tr)) {
      (*dispatch)(tr);
      return true;
    }
  }
  return false;
}

inline bool clipboard_command(const model::Command& self, const model::EditorState& state,
                              const model::DispatchFn* dispatch, model::ViewLike* view) {
  App* app = (App*)self.p;
  switch ((ClipboardAct)self.a) {
    case ClipboardAct::Copy: return clipboard_copy_or_cut(app, state, dispatch, view, false);
    case ClipboardAct::Cut: return clipboard_copy_or_cut(app, state, dispatch, view, true);
    case ClipboardAct::Paste: return clipboard_paste(app, state, dispatch, view, false);
    case ClipboardAct::PastePlainText: return clipboard_paste(app, state, dispatch, view, true);
  }
  return false;
}

inline model::Command clipboard_cmd(App* app, ClipboardAct act) {
  return {.run = clipboard_command, .a = (i32)act, .p = app};
}

inline model::PluginRef clipboard_plugin(App* app) {
  const model::NamedCommand cmds[] = {
      {"copy", clipboard_cmd(app, ClipboardAct::Copy)},
      {"cut", clipboard_cmd(app, ClipboardAct::Cut)},
      {"paste", clipboard_cmd(app, ClipboardAct::Paste)},
      {"pastePlainText", clipboard_cmd(app, ClipboardAct::PastePlainText)},
  };
  const model::KeyBinding copy_keys[] = {
      {"Mod-c", clipboard_cmd(app, ClipboardAct::Copy)},
  };
  const model::KeyBinding edit_keys[] = {
      {"Mod-x", clipboard_cmd(app, ClipboardAct::Cut)},
      {"Mod-v", clipboard_cmd(app, ClipboardAct::Paste)},
      {"Mod-Shift-v", clipboard_cmd(app, ClipboardAct::PastePlainText)},
  };
  model::PluginRef bundled[2] = {
      model::keymap_plugin({copy_keys, IW_COUNT(copy_keys)},
                           {.name = "editor-app-clipboard-copy-keys", .priority = 900, .edit_only = false}),
      model::keymap_plugin({edit_keys, IW_COUNT(edit_keys)},
                           {.name = "editor-app-clipboard-edit-keys", .priority = 900, .edit_only = true}),
  };
  return model::plugin_create({
      .name = "editor-app-clipboard",
      .plugins = {bundled, IW_COUNT(bundled)},
      .commands = {cmds, IW_COUNT(cmds)},
  });
}

}  // namespace editor_app

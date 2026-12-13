#pragma once
// What a save drops from the file: the HTML comments, tags and tag attributes of the source blocks
// it writes again (format::MdSourceSave::replaced) that the new bytes do not hold. The app asks
// before each such save (document.h). What a save took away is gone from the source it gives, so
// only new losses ask again.
//
// Each copy counts. For each run of replaced blocks (between two blocks the save keeps), the copies
// of each comment or tag in the run's source are matched with its copies in the bytes written for
// the run: unescaped ones are kept, escaped ones ("\<!-- c -->") turned into text. What is left over
// is removed, unless it is an opening tag the codec reads as a mark or node ("<b>c</b>" saves as
// "**c**"): then each of its attributes that mark or node does not write back is removed, per copy
// ("<a href="https://x.dev" rel="me">y</a>" saves as "[y](https://x.dev)" without rel="me"). The
// list item "- a <!-- c -->\n\n  <!-- c -->" with x typed after "a <!-- c -->" saves as
// "- a \<!-- c -->x": one copy turns into text, the other is removed. A run, not a block, so a
// block merged into the one before it ("a" and "b <!-- c -->" joined) keeps its comment as text.
#include "base/hash.h"
#include "format/dom.h"
#include "format/html.h"
#include "format/markdown_format.h"

namespace editor_app {

using namespace iw;

// The copies of the comments, tags or attributes that share a fate, and up to 3 of their texts.
struct DropList {
  u32 tags = 0;
  u32 attributes = 0;  // of tags kept as a mark or node
  u32 comments = 0;
  u32 distinct = 0;     // texts
  Array<String> shown;  // the first 3 texts, cut at 40 bytes
  bool any() const { return tags || attributes || comments; }
  u32 kinds() const { return (tags != 0) + (attributes != 0) + (comments != 0); }
};

struct Drops {
  DropList removed;
  DropList text;  // escaped: kept as text
  bool any() const { return removed.any() || text.any(); }
};

inline bool html_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// Only spaces, tabs and line ends.
inline bool blank_text(Str s) {
  for (char c : s)
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
  return true;
}
inline bool ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// A comment ("<!--" to "-->"; unclosed, just "<!--") or a tag ("<b>", "</b>", "<a href=x>") at
// text[start] == '<'. end is 0 when there is none ("< b", "<3").
struct HtmlItem {
  usize start = 0, end = 0;
  bool comment = false;
  bool close = false;
  bool escaped = false;  // after an odd number of backslashes
  Str name;              // a tag's
};

inline HtmlItem html_item(Str text, usize at, usize to) {
  HtmlItem it;
  it.start = at;
  const Str rest = sub(text, at, to - at);
  if (starts_with(rest, "<!--")) {
    it.comment = true;
    const isize e = find(rest, "-->", 2);  // "<!-->" is a whole comment
    it.end = e < 0 ? at + 4 : at + (usize)e + 3;
    return it;
  }
  usize k = at + 1;
  if (k < to && text[k] == '/') {
    it.close = true;
    ++k;
  }
  const usize name = k;
  if (k >= to || !ascii_alpha(text[k])) return it;
  while (k < to && (ascii_alpha(text[k]) || (text[k] >= '0' && text[k] <= '9') || text[k] == '-')) ++k;
  if (k >= to || !(html_space(text[k]) || text[k] == '/' || text[k] == '>')) return it;
  const isize gt = find(sub(text, 0, to), '>', k);
  if (gt < 0) return it;
  it.name = sub(text, name, k - name);
  it.end = (usize)gt + 1;
  return it;
}

// f(item) for each comment and tag in text[from, to).
template<typename F> void html_items(Str text, usize from, usize to, F&& f) {
  const Str range = sub(text, 0, to);
  for (usize i = from; i < to;) {
    const isize lt = find(range, '<', i);
    if (lt < 0) return;
    i = (usize)lt;
    HtmlItem it = html_item(text, i, to);
    if (!it.end) {
      ++i;
      continue;
    }
    usize k = i;
    while (k > from && text[k - 1] == '\\') --k;
    it.escaped = ((i - k) & 1) != 0;
    f(it);
    i = it.end;
  }
}

// The item's text as a key: whitespace runs as one space, and an escaped punctuation character
// without its backslash ("\<!-- a\_b -->" as the writer escapes "<!-- a_b -->"). shown, when not
// null, gets the key's text.
inline u64 html_key(Str text, const HtmlItem& it, String* shown) {
  u64 h = 1469598103934665603ull;
  bool space = false;
  const auto put = [&](char c) {
    h = (h ^ (u8)c) * 1099511628211ull;
    if (shown) shown->append(c);
  };
  for (usize i = it.start; i < it.end; ++i) {
    char c = text[i];
    if (c == '\\' && i + 1 < it.end && format::md_punct(text[i + 1])) {
      c = text[++i];
    } else if (html_space(c)) {
      space = true;
      continue;
    }
    if (space) put(' ');
    space = false;
    put(c);
  }
  return h;
}

inline u64 tag_name_key(Str name) {
  u64 h = 1469598103934665603ull;
  for (char c : name) h = (h ^ (u8)(c >= 'A' && c <= 'Z' ? c + 32 : c)) * 1099511628211ull;
  return h;
}

// Whether a decoded document holds more than plain text: a node other than a paragraph, an inline
// node or a mark. "<x>x</x>" reads as the paragraph "x", a lone "<span>" as an empty paragraph.
inline bool holds_markup(const model::Node* doc) {
  if (!doc) return false;
  for (i32 i = 0; i < doc->child_count(); ++i) {
    const model::Node* block = doc->child(i);
    if (block->type->name != Str("paragraph")) return true;
    for (i32 k = 0; k < block->child_count(); ++k)
      if (!block->child(k)->is_text() || block->child(k)->marks) return true;
  }
  return false;
}

// The first element below n named name, in any case ("<B>" parses as b).
inline const format::DomNode* element_named(const format::DomNode* n, Str name) {
  for (const format::DomNode* c = n->first_element(); c; c = c->next_element()) {
    bool same = c->name.len() == name.len();
    for (usize i = 0; same && i < name.len(); ++i) {
      const char k = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32) : name[i];
      same = c->name[i] == k;
    }
    if (same) return c;
    if (const format::DomNode* d = element_named(c, name)) return d;
  }
  return nullptr;
}

// Whether an element below n holds the attribute with the same value.
inline bool holds_attribute(const format::DomNode* n, const format::DomAttr& a) {
  for (const format::DomNode* c = n->first_element(); c; c = c->next_element()) {
    const Str* v = c->attr(a.name);
    if ((v && *v == a.value) || holds_attribute(c, a)) return true;
  }
  return false;
}

// How the codec reads an opening tag.
struct TagRead {
  bool converts = false;  // as a mark or node
  Array<String> lost;     // its attributes that do not come back, as name="value"
};

// The opening tag read before "x" and its closing tag, or alone when that is only text (an image
// block, "<img src="a.png">"): "<b>x</b>" is bold, "<x>x</x>" and "<span>x</span>" only their
// text. Each attribute of a tag that converts must come back, with the same value, on an element
// that the HTML writer writes for what it reads as: "<a href="https://x.dev" rel="me">" loses
// rel="me" (the link writes rel="noopener noreferrer nofollow"), "<b class="k">" loses class="k".
inline TagRead read_tag(const model::Configuration* config, Str tag, Str name) {
  TagRead r;
  String md;
  md.append(tag);
  md.append("x</");
  md.append(name);
  md.append(">");
  format::Decoded d = format::markdown_decode_source(config, md.str(), nullptr);
  if (!holds_markup(d.doc.get())) d = format::markdown_decode_source(config, tag, nullptr);
  if (!holds_markup(d.doc.get())) return r;
  r.converts = true;
  ArenaScope scope(scratch());
  const format::DomNode* source = format::dom_parse(tag, scratch());
  const format::DomNode* el = source ? element_named(source, name) : nullptr;
  if (!el || !el->attr_count) return r;
  String html;
  format::render_html(html, d.doc.get());
  const format::DomNode* written = format::dom_parse(html.str(), scratch());
  for (u32 i = 0; i < el->attr_count; ++i) {
    const format::DomAttr& a = el->attrs[i];
    if (written && holds_attribute(written, a)) continue;
    String s;
    s.append(a.name);
    if (a.value.len()) {
      s.append("=\"");
      for (char c : a.value) c == '"' ? s.append("&quot;") : s.append(c);
      s.append("\"");
    }
    r.lost.push(move(s));
  }
  return r;
}

struct DropSpan {
  u32 start = 0, end = 0;
};

// Counts runs into drops.
struct DropCounter {
  const model::Configuration* config = nullptr;
  Drops* drops = nullptr;
  HashMap<u64, u8> seen;    // key: 1 removed, 2 text
  HashMap<u64, u32> reads;  // an opening tag's key: its index in tags
  Array<TagRead> tags;

  struct Entry {
    u64 key = 0;
    String shown;
    Str text;  // the first copy
    Str name;
    bool comment = false;
    bool close = false;
    u32 source = 0, html = 0, escaped = 0;
  };

  // n copies of the item with this key and text go to list, counted in count.
  void add(DropList& list, u32& count, u8 bit, u64 key, Str shown, u32 n) {
    if (!n) return;
    count += n;
    u8& fates = seen.get_or_add(key);
    if (fates & bit) return;
    fates |= bit;
    ++list.distinct;
    if (list.shown.len >= 3) return;
    usize cut = shown.len();
    if (cut > 40) {
      cut = 40;
      while (cut && ((u8)shown[cut] & 0xC0) == 0x80) --cut;
    }
    String s;
    s.append(sub(shown, 0, cut));
    if (cut < shown.len()) s.append("...");
    list.shown.push(move(s));
  }
  void add(DropList& list, u8 bit, const Entry& e, u32 n) {
    add(list, e.comment ? list.comments : list.tags, bit, e.key, e.shown.str(), n);
  }

  const TagRead& read(const Entry& e) {
    bool added = false;
    u32& slot = reads.get_or_add(e.key, &added);
    if (added) {
      slot = (u32)tags.len;
      tags.push(read_tag(config, e.text, e.name));
    }
    return tags[slot];
  }

  // One run: the comments and tags of old_text's spans, found again in new_text's spans or not.
  void run(Str old_text, Slice<const DropSpan> old_spans, Str new_text, Slice<const DropSpan> new_spans) {
    Array<Entry> entries;
    HashMap<u64, u32> index;
    for (const DropSpan& s : old_spans)
      html_items(old_text, s.start, s.end, [&](const HtmlItem& it) {
        if (it.escaped) return;
        const u64 key = html_key(old_text, it, nullptr);
        bool added = false;
        u32& slot = index.get_or_add(key, &added);
        if (added) {
          slot = (u32)entries.len;
          Entry e;
          e.key = key;
          html_key(old_text, it, &e.shown);
          e.text = sub(old_text, it.start, it.end - it.start);
          e.name = it.name;
          e.comment = it.comment;
          e.close = it.close;
          entries.push(move(e));
        }
        ++entries[slot].source;
      });
    if (!entries.len) return;
    for (const DropSpan& s : new_spans)
      html_items(new_text, s.start, s.end, [&](const HtmlItem& it) {
        const u32* slot = index.find(html_key(new_text, it, nullptr));
        if (!slot) return;
        ++(it.escaped ? entries[*slot].escaped : entries[*slot].html);
      });
    HashMap<u64, u8> opened;
    for (const Entry& e : entries)
      if (!e.comment && !e.close) opened.set(tag_name_key(e.name), 1);
    for (const Entry& e : entries) {
      u32 rest = e.source - min(e.source, e.html);
      const u32 text = min(rest, e.escaped);
      rest -= text;
      if (rest && !e.comment && !e.close) {
        const TagRead& tag = read(e);
        if (tag.converts) {
          for (const String& a : tag.lost)  // keyed by its text, which (unlike a tag's) has no "<"
            add(drops->removed, drops->removed.attributes, 1, hash_of(a.str()), a.str(), rest);
          rest = 0;
        }
      }
      if (e.close && opened.find(tag_name_key(e.name))) continue;  // counted with its opening tag
      add(drops->text, 2, e, text);
      add(drops->removed, 1, e, rest);
    }
  }
};

// The source block whose first node is child i, or -1.
inline i32 source_block(const format::MdSource& src, u32 i) {
  u32 lo = 0, hi = (u32)src.blocks.len;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (src.blocks[mid].first < i) lo = mid + 1;
    else hi = mid;
  }
  return lo < src.blocks.len && src.blocks[lo].first == i ? (i32)lo : -1;
}

// What saving drops from src: saved is markdown_encode_source's result for it, and next the source
// that save gives (next.text: the new bytes, next.blocks: their spans in order).
inline Drops save_drops(const model::Configuration* config, const format::MdSource& src, const format::MdSourceSave& saved,
                        const format::MdSource& next) {
  Drops drops;
  DropCounter counter{.config = config, .drops = &drops};
  const Str old_text = src.text.str(), new_text = next.text.str();
  if (saved.plain) {
    const DropSpan all_old = {0, (u32)old_text.len()}, all_new = {0, (u32)new_text.len()};
    counter.run(old_text, {&all_old, 1}, new_text, {&all_new, 1});
    return drops;
  }
  const model::Node* doc = next.doc.get();
  const u32 n = (u32)src.blocks.len;
  if (!saved.replaced.len || !src.doc || !doc) return drops;
  bool any = false;
  for (u32 b : saved.replaced)
    html_items(old_text, src.blocks[b].start, src.blocks[b].end, [&](const HtmlItem& it) { any = any || !it.escaped; });
  if (!any) return drops;

  Array<u8> replaced, held, taken;
  replaced.resize(n);
  held.resize(n);
  taken.resize(n);
  for (u32 b : saved.replaced) replaced[b] = 1;
  const auto block_of = [&](const format::MdSourceBlock& span) {
    const u32* i = src.at.find(doc->child((i32)span.first));
    return i ? source_block(src, *i) : -1;
  };
  const auto same_bytes = [&](const format::MdSourceBlock& span, u32 b) {
    const format::MdSourceBlock& s = src.blocks[b];
    return sub(new_text, span.start, span.end - span.start) == sub(old_text, s.start, s.end - s.start);
  };
  for (const format::MdSourceBlock& span : next.blocks) {
    const i32 b = block_of(span);
    if (b >= 0 && !replaced[(u32)b]) held[(u32)b] = 1;
  }
  // Each span the save wrote belongs to the run after the block kept last before it: a kept span
  // holds a source block's nodes and bytes, or (after an undo) equal ones in the next kept block's place.
  const u32 spans = (u32)next.blocks.len;
  Array<i32> first, last, link;  // per anchor + 1: its written spans, linked
  first.resize(n + 1);
  last.resize(n + 1);
  link.resize(spans);
  for (u32 a = 0; a <= n; ++a) first[a] = last[a] = -1;
  i32 anchor = -1;
  for (u32 k = 0; k < spans; ++k) {
    const format::MdSourceBlock& span = next.blocks[k];
    i32 b = block_of(span);
    bool kept = b >= 0 && !replaced[(u32)b] && !taken[(u32)b] && span.count == src.blocks[(u32)b].count && same_bytes(span, (u32)b);
    if (!kept) {
      b = anchor + 1;
      while (b < (i32)n && replaced[(u32)b]) ++b;
      kept = b < (i32)n && !held[(u32)b] && !taken[(u32)b] && span.count == 1 && src.blocks[(u32)b].count == 1 &&
             same_bytes(span, (u32)b);
    }
    if (kept) {
      taken[(u32)b] = 1;
      anchor = b;
      continue;
    }
    const u32 a = (u32)(anchor + 1);
    link[k] = -1;
    if (last[a] < 0) first[a] = (i32)k;
    else link[(u32)last[a]] = (i32)k;
    last[a] = (i32)k;
  }
  Array<DropSpan> old_spans, new_spans;
  for (u32 a = 0; a <= n; ++a) {
    if (a && replaced[a - 1]) continue;  // anchors are kept blocks
    old_spans.clear();
    for (u32 b = a; b < n && replaced[b]; ++b) old_spans.push({src.blocks[b].start, src.blocks[b].end});
    if (!old_spans.len) continue;
    new_spans.clear();
    for (i32 k = first[a]; k >= 0; k = link[(u32)k]) new_spans.push({next.blocks[(u32)k].start, next.blocks[(u32)k].end});
    counter.run(old_text, old_spans.slice(), new_text, new_spans.slice());
  }
  return drops;
}

// "1 HTML tag", "2 HTML comments", "1 HTML tag and 2 HTML comments", "1 HTML tag, 1 HTML attribute
// and 2 HTML comments".
inline void append_counts(String& s, const DropList& list) {
  const u32 counts[] = {list.tags, list.attributes, list.comments};
  const char* const kinds[] = {"tag", "attribute", "comment"};
  u32 done = 0;
  for (u32 i = 0; i < 3; ++i) {
    if (!counts[i]) continue;
    if (done) s.append(cstr(done + 1 == list.kinds() ? " and " : ", "));
    s.appendf("%u HTML %s%s", counts[i], kinds[i], counts[i] == 1 ? "" : "s");
    ++done;
  }
}

// "<x>", "<x> and <y>", "<x>, <y> and <z>", "<x>, <y>, <z> and 2 more".
inline void append_shown(String& s, const DropList& list) {
  const u32 more = list.distinct - (u32)list.shown.len;
  for (u32 i = 0; i < list.shown.len; ++i) {
    if (i) s.append(cstr(i + 1 == list.shown.len && !more ? " and " : ", "));
    s.append(list.shown[i].str());
  }
  if (more) s.appendf(" and %u more", more);
}

// "Saving removes 1 HTML tag and turns 1 HTML comment into text".
inline void drops_title(String& s, const Drops& d) {
  s.append("Saving ");
  if (d.removed.any()) {
    s.append("removes ");
    append_counts(s, d.removed);
  }
  if (d.removed.any() && d.text.any()) s.append(cstr(d.removed.kinds() > 1 ? ", and " : " and "));
  if (d.text.any()) {
    s.append("turns ");
    append_counts(s, d.text);
    s.append(" into text");
  }
}

// "without <x>, and with <!-- one --> as text."
inline void drops_text(String& s, const Drops& d) {
  if (d.removed.any()) {
    s.append("without ");
    append_shown(s, d.removed);
  }
  if (d.removed.any() && d.text.any()) s.append(", and ");
  if (d.text.any()) {
    s.append("with ");
    append_shown(s, d.text);
    s.append(" as text");
  }
  s.append(".");
}

}  // namespace editor_app

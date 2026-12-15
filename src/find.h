#pragma once
// Find (Mod-f; the bar is in editor_app.h): the matches of a query in the document's text. For
// `the` in a document that has 12 of them, the bar selects the first one at or after the caret and
// shows "1 of 12"; Enter selects the next one and Shift-Enter the previous one, both going round
// at the ends.
//
// A match is a run of bytes in one textblock equal to the query's, ASCII letters in either case
// ("The" matches `the`). It may cross marks ("**th**e" matches `the`), not an inline leaf (a
// mention, a hard break) or the end of a block. Matches do not overlap: `aa` in "aaaa" matches at
// 0 and 2, from the block's start.
//
// The number of matches is a state field with its query, kept per transaction like the word
// count (counts.h): the changed blocks' matches are counted out and the new blocks' counted in, so
// a key in a paragraph of a 10,000-block document reads that paragraph twice. A new query reads
// the whole document once: the app walks it (find_walk), for the count and the match to select,
// and the transaction that selects the match carries the new field. Without a query (the bar is
// closed) a transaction reads nothing.
#include "counts.h"
#include "text/boundaries.h"

namespace editor_app {

inline const model::PluginKey kFindKey{"editor-app-find"};

struct FindOptions {
  bool match_case = false;
  bool whole_word = false;
  bool operator==(const FindOptions&) const = default;
};

struct Finds : model::RcObject {
  String query;  // ASCII letters lowered unless opts.match_case; empty: no find
  FindOptions opts;
  u64 matches = 0;
};

inline model::RcRef finds_make(Str query, u64 matches, FindOptions opts = {}) {
  Finds* f = heap_new<Finds>();
  f->destroy = [](const model::RcObject* v) { heap_delete((Finds*)v); };
  f->query.append(query);
  f->opts = opts;
  f->matches = matches;
  return model::RcRef::adopt(f);
}

inline char find_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

// Decodes the UTF-8 codepoint immediately before pos and reports whether it is a word character.
// Inline-leaf sentinels (0x01) and invalid or truncated UTF-8 sequences are treated as non-word.
inline bool find_word_before(Str text, usize pos) {
  if (pos == 0 || (u8)text[pos - 1] == 0x01) return false;
  usize start = pos - 1;
  const usize floor = pos >= 4 ? pos - 4 : 0;
  while (start > floor && (((u8)text[start]) & 0xC0) == 0x80) --start;
  u32 cp = 0;
  const u32 used = utf8_decode(text.ptr + start, pos - start, &cp);
  if (!used || start + used != pos || cp == 0x01) return false;
  return text::word_class(cp) == text::WordClass::Word;
}

inline bool find_word_at(Str text, usize pos) {
  if (pos >= text.len() || (u8)text[pos] == 0x01) return false;
  u32 cp = 0;
  const u32 used = utf8_decode(text.ptr + pos, text.len() - pos, &cp);
  if (!used || cp == 0x01) return false;
  return text::word_class(cp) == text::WordClass::Word;
}

// query prepared for matching, into out: ASCII letters lowered unless match_case is set.
inline void find_query_of(Str query, String& out, bool match_case = false) {
  out.clear();
  if (match_case) {
    out.append(query);
    return;
  }
  for (usize i = 0; i < query.len(); ++i) out.append(find_lower(query[i]));
}

// A textblock's text as find reads it, into out: ASCII letters lowered unless match_case is set,
// and a byte 0x01 for each position of a child that is not text (1 for an inline leaf), so that
// offset i in out is the block's content offset i.
inline void find_text(const model::Node* block, String& out, bool match_case = false) {
  out.clear();
  block->content().for_each([&](const model::Node* child, i32, i32) {
    if (child->is_text()) {
      const Str t = child->text();
      if (match_case) {
        out.append(t);
      } else {
        for (usize i = 0; i < t.len(); ++i) out.append(find_lower(t[i]));
      }
    } else {
      for (i32 i = 0; i < child->node_size(); ++i) out.append('\x01');
    }
  });
}

// Calls f(offset) for each match of query (prepared for opts.match_case, not empty) in text, from
// its start and not overlapping, and returns how many there are. When whole_word is set, requires
// non-word boundaries on both sides of the match.
template<typename F> u64 each_match(Str text, Str query, const F& f, bool whole_word = false) {
  u64 n = 0;
  const usize qlen = query.len();
  for (usize at = 0; at + qlen <= text.len();) {
    const isize i = find(text, query, at);
    if (i < 0) break;
    const usize pos = (usize)i;
    if (whole_word) {
      if (find_word_before(text, pos) || find_word_at(text, pos + qlen)) {
        at = pos + 1;
        continue;
      }
    }
    f(pos);
    ++n;
    at = pos + qlen;
  }
  return n;
}

inline u64 textblock_matches(const model::Node* block, Str query, String& text, FindOptions opts = {}) {
  find_text(block, text, opts.match_case);
  return each_match(text.str(), query, [](usize) {}, opts.whole_word);
}

// The field of a new state (a new document, a file read): query's matches in all of doc.
inline model::RcRef finds_of(const model::Node* doc, Str query, String& text, CountWork* work, FindOptions opts = {}) {
  if (!query.len()) return finds_make(Str(), 0, opts);
  const auto count = [query, opts, &text](const model::Node* block) { return textblock_matches(block, query, text, opts); };
  return finds_make(query, block_total(doc, count, work), opts);
}

// The field after tr: the one tr carries (a new query, toggled options, a closed bar), else value
// itself when the number stays (no query, no change to the document, a key away from the matches),
// else a new Finds. runs and text are scratch. When touched_match is non-null, sets *touched_match
// if any changed textblock contained at least one match before or after the transaction.
inline model::RcRef finds_next(const model::RcObject* value, const model::Transaction& tr, Array<BlockRun>& runs, String& text,
                               CountWork* work, bool* touched_match = nullptr) {
  if (touched_match) *touched_match = false;
  if (const model::MetaValue* m = tr.get_meta(&kFindKey)) return m->obj;
  const Finds* f = (const Finds*)value;
  if (!f->query.len() || !tr.doc_changed()) return model::RcRef(value);
  const Str query = f->query.str();
  const FindOptions opts = f->opts;
  bool touched = false;
  const auto count = [query, opts, &text, &touched](const model::Node* block) {
    const u64 n = textblock_matches(block, query, text, opts);
    if (n) touched = true;
    return n;
  };
  const i64 d = doc_delta(tr, runs, count, work);
  if (touched_match) *touched_match = touched;
  if (!d) return model::RcRef(value);
  return finds_make(query, (u64)((i64)f->matches + d), opts);
}

// The field of a state made with find_plugin (document.h); null without it.
inline const Finds* finds_in(const model::EditorState& state) { return (const Finds*)state.field(&kFindKey); }

// A match: [from, to) in the document, the top-level block that holds it, and its number (1 for
// the document's first; 0: none).
struct FindHit {
  i32 from = 0;
  i32 to = 0;
  u32 block = 0;
  u64 number = 0;
};

struct FindRange {
  i32 from = 0;
  i32 to = 0;
};

// Calls f(textblock, pos, top) for each textblock of doc in top-level blocks [from_block, to_block)
// in order: pos is the position before it and top the index of the top-level block that holds it.
template<typename F> void each_textblock_in(const model::Node* doc, u32 from_block, u32 to_block, const F& f) {
  const u32 total = (u32)doc->child_count();
  if (from_block >= total || from_block >= to_block) return;
  if (to_block > total) to_block = total;
  i32 offset = doc->content().offset_at((i32)from_block);
  for (u32 index = from_block; index < to_block; ++index) {
    const model::Node* top = doc->child((i32)index);
    if (top->is_textblock()) {
      f(top, offset, index);
    } else {
      top->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
        if (!n->is_textblock()) return true;
        f(n, offset + 1 + pos, index);
        return false;
      });
    }
    offset += top->node_size();
  }
}

// Calls f(textblock, pos, top) for each textblock of doc in order: pos is the position before it
// and top the index of the top-level block that holds it.
template<typename F> void each_textblock(const model::Node* doc, const F& f) {
  doc->content().for_each([&](const model::Node* top, i32 offset, i32 index) {
    if (top->is_textblock()) {
      f(top, offset, (u32)index);
      return;
    }
    top->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
      if (!n->is_textblock()) return true;
      f(n, offset + 1 + pos, (u32)index);
      return false;
    });
  });
}

// One walk over doc for query (prepared for opts.match_case, not empty): returns the number of
// matches, and in hit the one to select from position at. Forward: the first match that starts at
// or after at, else the first one. Backward: the last one that starts before at, else the last one.
inline u64 find_walk(const model::Node* doc, Str query, i32 at, bool forward, String& text, FindHit* hit, CountWork* work,
                     FindOptions opts = {}) {
  u64 n = 0;
  FindHit first, last, chosen;
  each_textblock(doc, [&](const model::Node* block, i32 pos, u32 top) {
    ++work->scanned;
    find_text(block, text, opts.match_case);
    each_match(
        text.str(), query,
        [&](usize i) {
          const i32 from = pos + 1 + (i32)i;
          const FindHit h{from, from + (i32)query.len(), top, ++n};
          if (h.number == 1) first = h;
          last = h;
          if (forward ? !chosen.number && from >= at : from < at) chosen = h;
        },
        opts.whole_word);
  });
  *hit = chosen.number ? chosen : forward ? first : last;
  return n;
}

// Collects every match [from, to) of query in doc in document order into out.
inline u64 find_collect(const model::Node* doc, Str query, FindOptions opts, String& text, Array<FindRange>* out,
                        CountWork* work) {
  out->clear();
  if (!query.len()) return 0;
  each_textblock(doc, [&](const model::Node* block, i32 pos, u32) {
    if (work) ++work->scanned;
    find_text(block, text, opts.match_case);
    each_match(
        text.str(), query,
        [&](usize i) {
          const i32 from = pos + 1 + (i32)i;
          out->push({from, from + (i32)query.len()});
        },
        opts.whole_word);
  });
  return (u64)out->len;
}

// The bar's count into out: "3 of 12" when the selection is on match at (0: on none), else
// "12 matches", "1 match" or "No matches".
inline void append_find_label(String& out, u64 at, u64 matches) {
  if (at) {
    append_number(out, at);
    out.append(" of ");
    append_number(out, matches);
  } else if (!matches) {
    out.append("No matches");
  } else {
    append_number(out, matches);
    out.append(matches == 1 ? Str(" match") : Str(" matches"));
  }
}

}  // namespace editor_app

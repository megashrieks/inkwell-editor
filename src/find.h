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

namespace editor_app {

inline const model::PluginKey kFindKey{"editor-app-find"};

struct Finds : model::RcObject {
  String query;  // ASCII letters lowered; empty: no find
  u64 matches = 0;
};

inline model::RcRef finds_make(Str query, u64 matches) {
  Finds* f = heap_new<Finds>();
  f->destroy = [](const model::RcObject* v) { heap_delete((Finds*)v); };
  f->query.append(query);
  f->matches = matches;
  return model::RcRef::adopt(f);
}

inline char find_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

// query with its ASCII letters lowered, into out: "The" is "the".
inline void find_query_of(Str query, String& out) {
  out.clear();
  for (usize i = 0; i < query.len(); ++i) out.append(find_lower(query[i]));
}

// A textblock's text as find reads it, into out: ASCII letters lowered, and a byte 0x01 for each
// position of a child that is not text (1 for an inline leaf), so that offset i in out is the
// block's content offset i.
inline void find_text(const model::Node* block, String& out) {
  out.clear();
  block->content().for_each([&](const model::Node* child, i32, i32) {
    if (child->is_text()) {
      const Str t = child->text();
      for (usize i = 0; i < t.len(); ++i) out.append(find_lower(t[i]));
    } else {
      for (i32 i = 0; i < child->node_size(); ++i) out.append('\x01');
    }
  });
}

// Calls f(offset) for each match of query (lowered, not empty) in text, from its start and not
// overlapping, and returns how many there are.
template<typename F> u64 each_match(Str text, Str query, const F& f) {
  u64 n = 0;
  for (usize at = 0; at + query.len() <= text.len();) {
    const isize i = find(text, query, at);
    if (i < 0) break;
    f((usize)i);
    ++n;
    at = (usize)i + query.len();
  }
  return n;
}

inline u64 textblock_matches(const model::Node* block, Str query, String& text) {
  find_text(block, text);
  return each_match(text.str(), query, [](usize) {});
}

// The field of a new state (a new document, a file read): query's matches in all of doc.
inline model::RcRef finds_of(const model::Node* doc, Str query, String& text, CountWork* work) {
  if (!query.len()) return finds_make(Str(), 0);
  const auto count = [query, &text](const model::Node* block) { return textblock_matches(block, query, text); };
  return finds_make(query, block_total(doc, count, work));
}

// The field after tr: the one tr carries (a new query, a closed bar), else value itself when the
// number stays (no query, no change to the document, a key away from the matches), else a new
// Finds. runs and text are scratch.
inline model::RcRef finds_next(const model::RcObject* value, const model::Transaction& tr, Array<BlockRun>& runs, String& text,
                               CountWork* work) {
  if (const model::MetaValue* m = tr.get_meta(&kFindKey)) return m->obj;
  const Finds* f = (const Finds*)value;
  if (!f->query.len() || !tr.doc_changed()) return model::RcRef(value);
  const Str query = f->query.str();
  const auto count = [query, &text](const model::Node* block) { return textblock_matches(block, query, text); };
  const i64 d = doc_delta(tr, runs, count, work);
  if (!d) return model::RcRef(value);
  return finds_make(query, (u64)((i64)f->matches + d));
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

// One walk over doc for query (lowered, not empty): returns the number of matches, and in hit the
// one to select from position at. Forward: the first match that starts at or after at, else the
// first one. Backward: the last one that starts before at, else the last one.
inline u64 find_walk(const model::Node* doc, Str query, i32 at, bool forward, String& text, FindHit* hit, CountWork* work) {
  u64 n = 0;
  FindHit first, last, chosen;
  each_textblock(doc, [&](const model::Node* block, i32 pos, u32 top) {
    ++work->scanned;
    find_text(block, text);
    each_match(text.str(), query, [&](usize i) {
      const i32 from = pos + 1 + (i32)i;
      const FindHit h{from, from + (i32)query.len(), top, ++n};
      if (h.number == 1) first = h;
      last = h;
      if (forward ? !chosen.number && from >= at : from < at) chosen = h;
    });
  });
  *hit = chosen.number ? chosen : forward ? first : last;
  return n;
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

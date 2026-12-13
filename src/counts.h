#pragma once
// The word count in the status line ("1,204 words"): a state field with the document's total. Each
// transaction updates it from the top-level blocks its steps changed (changed_blocks, outline.h),
// never by a walk over the document: the changed blocks of its first document are counted out and
// those of its last one counted in. Two blocks that hold blocks (a list, a quote, a table) read
// only the children that differ, so a key in item 1,000 of a 2,000-item list reads 2 textblocks
// (the item's paragraph before and after the key), not 4,000.
//
// A word is a run of characters other than ASCII white space (space, tab, line ends, form feed,
// vertical tab) in one textblock. Marks do not split one ("**bo**ld" is 1 word), a hard break
// does. An inline leaf counts as its text (NodeSpec::to_text): "@Dana Whitfield" is 2 words and
// "[[Quarterly planning notes]]" 3; a leaf without text adds none. Block leaves (an image, a rule)
// hold no words. Other spaces join words: "a", U+00A0, "b" is 1 word.
#include "outline.h"

namespace editor_app {

inline const model::PluginKey kCountsKey{"editor-app-counts"};

struct Counts : model::RcObject {
  u64 words = 0;
};

// The work of the updates, for the counter tests: top-level blocks changed (each run's larger
// side) and textblocks read (counted out or in).
struct CountWork {
  u64 changed = 0;
  u64 scanned = 0;
};

inline model::RcRef counts_make(u64 words) {
  Counts* c = heap_new<Counts>();
  c->destroy = [](const model::RcObject* v) { heap_delete((Counts*)v); };
  c->words = words;
  return model::RcRef::adopt(c);
}

// Adds the words that start in s to words. in: the text before s ended inside a word, and on
// return s does.
inline void count_words(Str s, u64& words, bool& in) {
  for (usize i = 0; i < s.len(); ++i) {
    const u8 c = (u8)s[i];
    const bool word = c != ' ' && (c < '\t' || c > '\r');
    words += (u64)(word && !in);
    in = word;
  }
}

// The words of a textblock, its inline leaves' text included. text is scratch for that text.
inline u64 textblock_words(const model::Node* block, String& text) {
  u64 words = 0;
  bool in = false;
  block->content().descendants([&](const model::Node* n, i32, const model::Node*, i32) {
    if (n->is_text()) {
      count_words(n->text(), words, in);
    } else if (n->is_leaf() && n->type->to_text) {
      text.clear();
      n->type->to_text(n, text);
      count_words(text.str(), words, in);
    }
    return true;
  });
  return words;
}

// The functions below keep a total of something counted per textblock (the words here, a query's
// matches in find.h) across transactions. count(textblock) returns a textblock's part.

// The total of block n: its own part when it is a textblock, else those of the textblocks it holds.
template<typename F> u64 block_total(const model::Node* n, const F& count, CountWork* work) {
  if (n->is_textblock()) {
    ++work->scanned;
    return count(n);
  }
  u64 total = 0;
  n->for_each([&](const model::Node* child, i32, i32) { total += block_total(child, count, work); });
  return total;
}

template<typename F> i64 block_delta(const model::Node* a, const model::Node* b, const F& count, CountWork* work);

// What children [b0, b1) of fb add to the total over children [a0, a1) of fa (a loss: negative).
// Ranges of the same length pair their children in order: a bullet list made a numbered one has
// new items around the same paragraphs, and reads none of them. Otherwise the first children of the
// two ranges count as one child that changed, and so do the last ones: a paragraph joined to the
// 2,000-item list before it, as its last item, reads that item and the paragraph, not the list's
// 2,000 items twice. The children between are counted out and in.
template<typename F>
i64 range_delta(const model::Fragment& fa, i32 a0, i32 a1, const model::Fragment& fb, i32 b0, i32 b1, const F& count,
                CountWork* work) {
  i64 d = 0;
  if (a1 - a0 == b1 - b0) {
    for (; a0 < a1; ++a0, ++b0) d += block_delta(fa.child(a0), fb.child(b0), count, work);
    return d;
  }
  if (a0 < a1 && b0 < b1) d += block_delta(fa.child(a0++), fb.child(b0++), count, work);
  if (a0 < a1 && b0 < b1) d += block_delta(fa.child(--a1), fb.child(--b1), count, work);
  for (; a0 < a1; ++a0) d -= (i64)block_total(fa.child(a0), count, work);
  for (; b0 < b1; ++b0) d += (i64)block_total(fb.child(b0), count, work);
  return d;
}

// What block b, which replaced block a, adds to the total. Two blocks that hold blocks compare the
// children between the ones they share at both ends (Fragment::shared_prefix and shared_suffix),
// whatever their types.
template<typename F> i64 block_delta(const model::Node* a, const model::Node* b, const F& count, CountWork* work) {
  if (a == b) return 0;
  if (a->is_textblock() || b->is_textblock() || a->is_leaf() || b->is_leaf())
    return (i64)block_total(b, count, work) - (i64)block_total(a, count, work);
  const model::Fragment& fa = a->content();
  const model::Fragment& fb = b->content();
  const i32 na = fa.child_count(), nb = fb.child_count();
  const i32 p = fa.shared_prefix(fb);
  const i32 s = fa.shared_suffix(fb, min(na, nb) - p);
  return range_delta(fa, p, na - s, fb, p, nb - s, count, work);
}

// What tr adds to the total of its first document: the top-level blocks its steps changed
// (changed_blocks, into runs) against the ones they replaced.
template<typename F> i64 doc_delta(const model::Transaction& tr, Array<BlockRun>& runs, const F& count, CountWork* work) {
  changed_blocks(tr, runs);
  const model::Fragment& before = tr.before()->content();
  const model::Fragment& after = tr.doc->content();
  i64 d = 0;
  for (const BlockRun& r : runs) {
    work->changed += max(r.old_to - r.old_from, r.to - r.from);
    d += range_delta(before, (i32)r.old_from, (i32)r.old_to, after, (i32)r.from, (i32)r.to, count, work);
  }
  return d;
}

// The count of a whole document (a new state: a new document, a file read).
inline model::RcRef counts_of(const model::Node* doc, String& text, CountWork* work) {
  const auto count = [&text](const model::Node* block) { return textblock_words(block, text); };
  return counts_make(block_total(doc, count, work));
}

// The count after tr: value itself when the total stays (a key inside a word, a space after one),
// else a new Counts. runs and text are scratch, kept between calls so that such a key allocates
// nothing.
inline model::RcRef counts_next(const model::RcObject* value, const model::Transaction& tr, Array<BlockRun>& runs, String& text,
                                CountWork* work) {
  if (!tr.doc_changed()) return model::RcRef(value);
  const auto count = [&text](const model::Node* block) { return textblock_words(block, text); };
  const i64 d = doc_delta(tr, runs, count, work);
  if (!d) return model::RcRef(value);
  return counts_make((u64)((i64)((const Counts*)value)->words + d));
}

// The counts of a state made with count_plugin (document.h); null without it.
inline const Counts* counts_in(const model::EditorState& state) { return (const Counts*)state.field(&kCountsKey); }

// n with a comma between groups of 3 digits: "1,204".
inline void append_number(String& out, u64 n) {
  char digits[32];
  u32 len = 0;
  do {
    if (len % 4 == 3) digits[len++] = ',';
    digits[len++] = (char)('0' + n % 10);
    n /= 10;
  } while (n);
  while (len) out.append(digits[--len]);
}

// "1,204 words", "1 word", "0 words".
inline void append_words(String& out, u64 n) {
  append_number(out, n);
  out.append(n == 1 ? Str(" word") : Str(" words"));
}

}  // namespace editor_app

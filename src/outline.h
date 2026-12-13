#pragma once
// The document's outline: its top-level headings in order, which the window makes room for beside
// the text (editor_app.h). A state field holds the list. Each transaction updates it from the
// top-level blocks its steps changed (changed_blocks), never by a walk over the document: in a
// 10,000-block document with 50 headings, a key in a paragraph looks at that paragraph only and
// keeps the list (the same object), and "# " typed at the start of a paragraph adds its heading. A
// heading inside another block (a quote, a list item) is not listed.
#include "model/state.h"

namespace editor_app {

using namespace iw;

// Top-level blocks a transaction changed: blocks [old_from, old_to) of its first document became
// blocks [from, to) of its last one.
struct BlockRun {
  u32 old_from = 0, old_to = 0;
  u32 from = 0, to = 0;
};

// Adds a change of the current document to runs (sorted, with unchanged blocks between them):
// blocks [at, end) became [at, new_end). The runs it overlaps or touches merge with it, and the
// runs after it move by its change in block count.
inline void add_block_change(Array<BlockRun>& runs, u32 at, u32 end, u32 new_end) {
  u32 i = 0;
  i64 shift = 0;  // from - old_from in the unchanged blocks before at
  for (; i < runs.len && runs[i].to < at; ++i) shift = (i64)runs[i].to - (i64)runs[i].old_to;
  u32 j = i;
  while (j < runs.len && runs[j].from <= end) ++j;
  BlockRun m;
  m.from = at;
  m.old_from = (u32)((i64)at - shift);
  u32 last = end;
  if (j > i && runs[i].from <= at) {
    m.from = runs[i].from;
    m.old_from = runs[i].old_from;
  }
  if (j > i && runs[j - 1].to >= end) {
    last = runs[j - 1].to;
    m.old_to = runs[j - 1].old_to;
  } else {
    const i64 after = j > i ? (i64)runs[j - 1].to - (i64)runs[j - 1].old_to : shift;
    m.old_to = (u32)((i64)end - after);
  }
  const i64 d = (i64)new_end - (i64)end;
  m.to = (u32)((i64)last + d);
  for (u32 k = j; k < runs.len; ++k) {
    runs[k].from = (u32)((i64)runs[k].from + d);
    runs[k].to = (u32)((i64)runs[k].to + d);
  }
  if (j == i) {
    runs.insert(i, m);
    return;
  }
  runs[i] = m;
  runs.remove_range(i + 1, j);
}

// The top-level blocks tr's steps changed, as runs. A step's change is the children between the
// ones its input and output share at both ends (Fragment::shared_prefix and shared_suffix: O(log n)
// after a local edit), so two steps that change blocks 3 and 9,000 give two runs, not the 8,998
// blocks between them.
inline void changed_blocks(const model::Transaction& tr, Array<BlockRun>& runs) {
  runs.clear();
  for (u32 i = 0; i < tr.steps.len; ++i) {
    const model::Node* a = tr.docs[i].get();
    const model::Node* b = i + 1 < tr.docs.len ? tr.docs[i + 1].get() : tr.doc.get();
    if (a == b) continue;
    const model::Fragment& fa = a->content();
    const model::Fragment& fb = b->content();
    const u32 na = (u32)fa.child_count(), nb = (u32)fb.child_count();
    const u32 p = (u32)fa.shared_prefix(fb);
    const u32 s = (u32)fa.shared_suffix(fb, (i32)(min(na, nb) - p));
    if (p + s == na && p + s == nb) continue;  // the document's attributes only
    add_block_change(runs, p, na - s, nb - s);
  }
}

inline const model::PluginKey kOutlineKey{"editor-app-outline"};

struct Heading {
  u32 block = 0;        // its index among the document's children
  model::NodeRef node;  // the heading (its level and text)
};

struct Outline : model::RcObject {
  Array<Heading> headings;
};

// The work of the updates, for the counter tests: blocks changed (each run's larger side) and
// blocks looked at; and the block tops the window read to find the heading at the view's top.
struct OutlineWork {
  u64 changed = 0;
  u64 scanned = 0;
  u64 tops = 0;
};

inline bool is_heading(const model::Node* n) { return n->type->name == Str("heading"); }
inline i32 heading_level(const model::Node* n) { return n->attr("level").int_or(1); }

inline Outline* outline_new() {
  Outline* o = heap_new<Outline>();
  o->destroy = [](const model::RcObject* v) { heap_delete((Outline*)v); };
  return o;
}

// The headings of a whole document (a new state: a new document, a file read).
inline model::RcRef outline_of(const model::Node* doc, OutlineWork* work) {
  Outline* o = outline_new();
  doc->content().for_each([&](const model::Node* child, i32, i32 index) {
    if (is_heading(child)) o->headings.push({(u32)index, model::NodeRef(child)});
  });
  work->scanned += (u64)doc->child_count();
  return model::RcRef::adopt(o);
}

// The first heading in headings at or after block b (headings.len: none), by binary search.
inline u32 first_heading_at(const Array<Heading>& headings, u32 b) {
  u32 lo = 0, hi = headings.len;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (headings[mid].block < b) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

// The list after tr: the headings in the runs' old blocks go, the headings in their new blocks come
// in, and the ones after a run move by its change in block count. value itself when that changes
// nothing (a key in a paragraph: one block looked at, two binary searches in the list). runs and
// found are scratch, kept between calls so that a key allocates nothing.
inline model::RcRef outline_next(const model::RcObject* value, const model::Transaction& tr, Array<BlockRun>& runs,
                                 Array<Heading>& found, OutlineWork* work) {
  if (!tr.doc_changed()) return model::RcRef(value);
  changed_blocks(tr, runs);
  if (!runs.len) return model::RcRef(value);
  const Array<Heading>& old = ((const Outline*)value)->headings;
  const model::Node* doc = tr.doc.get();
  found.clear();
  bool touched = false;
  u32 k = 0;
  i64 shift = 0;
  for (const BlockRun& r : runs) {
    work->changed += max(r.old_to - r.old_from, r.to - r.from);
    const u32 a = first_heading_at(old, r.old_from);
    touched |= shift != 0 && a > k;  // headings between two runs move
    k = first_heading_at(old, r.old_to);
    touched |= k > a;  // headings in the run's old blocks go
    for (u32 b = r.from; b < r.to; ++b) {
      const model::Node* n = doc->child((i32)b);
      ++work->scanned;
      if (!is_heading(n)) continue;
      found.push({b, model::NodeRef(n)});
      touched = true;
    }
    shift += (i64)(r.to - r.from) - (i64)(r.old_to - r.old_from);
  }
  if (!touched && !(shift && k < old.len)) return model::RcRef(value);
  Outline* next = outline_new();
  Array<Heading>& out = next->headings;
  k = 0;
  shift = 0;
  u32 f = 0;
  for (const BlockRun& r : runs) {
    for (; k < old.len && old[k].block < r.old_from; ++k) out.push({(u32)((i64)old[k].block + shift), old[k].node});
    while (k < old.len && old[k].block < r.old_to) ++k;
    for (; f < found.len && found[f].block < r.to; ++f) out.push({found[f].block, found[f].node});
    shift += (i64)(r.to - r.from) - (i64)(r.old_to - r.old_from);
  }
  for (; k < old.len; ++k) out.push({(u32)((i64)old[k].block + shift), old[k].node});
  found.clear();
  return model::RcRef::adopt(next);
}

// The outline of a state made with outline_plugin (document.h); null without it.
inline const Outline* outline_in(const model::EditorState& state) { return (const Outline*)state.field(&kOutlineKey); }

constexpr u32 kNoHeading = 0xffffffffu;

// The heading at the top of the view: the last one whose top (top(block), px down the document) is
// at or above offset, the view's top edge; kNoHeading above the first heading. A binary search: 6
// tops read for 50 headings. With "## Part i" at block 200 x i, offset 49,000 (block 2,000 at 24.5
// px a block) gives Part 10, and 48,999 gives Part 9. Half a pixel of slack keeps a heading
// scrolled to the top exactly (scroll_offset() == its top) marked.
template<typename F> u32 active_heading(const Array<Heading>& headings, f64 offset, F&& top) {
  u32 lo = 0, hi = headings.len;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (top(headings[mid].block) <= offset + 0.5) lo = mid + 1;
    else hi = mid;
  }
  return lo ? lo - 1 : kNoHeading;
}

// Where block b of a transaction's first document is in its last one, from the transaction's runs
// (changed_blocks): moved by the runs before it, and kept in place by a run of as many blocks as it
// had (typing in it). kNoHeading when a run of another size took it: with blocks [5, 9) become
// [5, 6), block 7 is gone, and block 12 is block 9.
inline u32 block_after(const Array<BlockRun>& runs, u32 b) {
  i64 shift = 0;
  for (const BlockRun& r : runs) {
    if (b < r.old_from) break;
    if (b < r.old_to) return r.to - r.from == r.old_to - r.old_from ? r.from + (b - r.old_from) : kNoHeading;
    shift = (i64)r.to - (i64)r.old_to;
  }
  return (u32)((i64)b + shift);
}

// How deep each heading sits in the list: under the last heading before it with a lower level.
// "# A", "### B", "## C", "### D" give 0, 1, 1 and 2, so B does not hang 2 steps under A.
struct HeadingNest {
  i32 levels[6] = {};
  u32 n = 0;
  u32 next(i32 level) {
    level = clamp(level, 1, 6);
    while (n && levels[n - 1] >= level) --n;
    levels[n] = level;
    return n++;
  }
};

}  // namespace editor_app

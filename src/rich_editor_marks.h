#pragma once
// The registry of mounted owners and the placer of the caret and selection marks (part of
// editor_view.h, which includes this header at its end).
//
// Registry. Every owner (a row, or a nested block component) registers a slot under its key when it
// renders: its parent's slot, its tick, its element and what it built (EditorShown). A key leads to
// its slot through one hash lookup, so a position leads to the owner showing it through a
// find_index and a lookup per level, never a walk of the mounted rows. Slots of unmounted owners
// go to a free list: scrolling rows in and out allocates nothing after warm-up.
//
// Placer. A component after the list, ticked by every state change, every owner mount and every
// change of the view's width. Its layout effect runs after layout, finds the mounted owners the
// selection shows in (the head's, a gap cursor's block, a selected node's, the rendered blocks a
// range covers) and records their marks (EditorCore::marks, indexed by the owner's slot). Its work
// is O(depth) for each of those plus the owners that held marks before, and the laid-out lines of
// the textblocks a range covers in part; never O(mounted rows) beyond the rows a range covers.
//
// Marks. An owner renders a component per caret or partial selection mark of its block
// (editor_mark: a clip box and a fill, both as large as the block) and the placer moves the two
// elements by translation, so a caret moving inside its textblock, or blinking, repaints its old
// and new rects without a render or a layout. A frame (a node selection) has no component: its
// owner draws a ring inside the selected chip, or over the whole selected block. An owner renders
// again only when its marks change in kind, node or count (a caret entering or leaving its block, a
// frame going to another chip, a range covering one more chip or wrapping onto one more line); it
// draws the marks the placer recorded or, while those are older than the state, what the state's
// main selection puts in its block (a hidden caret at its cursor or gap cursor, a frame on its
// selected node, the range marks it drew while one range still reaches its row), which the placer
// then moves into place: a mark toggled over the selected "two" in "one two three" renders the row
// once.
//
// Selection. A range paints per owner. A block it covers whole (a leaf it touches, a container
// whose whole content it covers) gets a full mark: an overlay as large as the block, needing no
// rect. The overlay paints under the block's content, so a block in it that paints its own
// background (a code block in a covered list item) gets a full mark of its own, found through the
// slots holding such blocks only (editor_place_opaque). A textblock it covers in part gets a
// partial mark per rect, the covered text of each visual line merged into one span: at most three
// in left to right text (the first line from the range's start to the right edge, the lines
// between as one block, the last line from the left edge to the range's end). Its chips the range
// selects get a covered mark: they render in the selection's color. A container it covers in part
// passes the range on to its children (their indentation stays unpainted). Rects reach the box's
// edges where the range goes on, so the selection shows no gap between consecutive blocks. The
// fills paint at -z-10 in the block's stacking context: above its background, under its text.
// Their color is the root's --iw-sel (the theme's selection while focused, muted otherwise), so a
// focus change renders no block.
//
// A multi selection paints every part: the main part's head has the blinking caret, the cursors of
// the other parts show carets that do not blink, hidden while the view is not focused.
#include "rich_editor_view.h"

namespace iw::editor::detail {

// A slot for key's owner: its own when it renders again, else a fresh or reused one. A new slot
// ticks the placer: the marks of a block that scrolled in or was rebuilt follow.
inline u32 editor_register(EditorCore* c, u64 key, u32 parent, u32 index, const ui::StateHandle<u32>& tick,
                           const ui::Ref<ui::Element*>& element, const ui::Ref<ui::Element*>& text_element) {
  if (const u32* found = c->slot_of_key.find(key)) {
    if (editor_same(c->slots[*found].tick, tick)) return *found;
  }
  // Another owner of the key (a row remounting before the old one's cleanup ran) keeps its slot
  // until its cleanup frees it; the key leads here from now on.
  u32 s = 0;
  if (c->free_slots.len) {
    s = c->free_slots.last();
    c->free_slots.pop();
  } else {
    s = c->slots.len;
    c->slots.emplace();
  }
  EditorBlockSlot& b = c->slots[s];
  b.key = key;
  b.parent = parent;
  b.index = index;
  b.row_pos = kEditorNoSlot;
  b.mark_first = 0;
  b.mark_count = 0;
  b.tick = tick;
  b.element = element;
  b.text_element = text_element;
  b.placed = 0;
  editor_drop_drawn(c, b);
  b.rendered_frame = 0;
  b.rendered_change = 0;
  b.opaque_count = 0;
  b.opaque_first = b.opaque_next = b.opaque_prev = kEditorNoSlot;
  b.opaque_parent = parent;
  b.code_pos = kEditorNoSlot;
  b.code_rects.clear();
  b.hl_rects.clear();
  b.opaque = false;
  b.has_code = false;
  b.listed = false;
  b.live = true;
  if (parent == kEditorNoSlot) {
    b.row_pos = c->row_slots.len;
    c->row_slots.push(s);
    ++c->stats.rows_mounted;
  }
  c->slot_of_key.set(key, s);
  editor_tick(c->placer);
  return s;
}

inline void editor_drop_drawn(EditorCore* c, EditorBlockSlot& b) {
  b.drawn.clear();
  if (b.drawn.cap) c->spare_drawn.push(move(b.drawn));
}

// Slot s joins the list of slot p's children holding opaque blocks (at its front), or leaves it.
inline void editor_opaque_link(EditorCore* c, u32 s, u32 p) {
  EditorBlockSlot& b = c->slots[s];
  EditorBlockSlot& up = c->slots[p];
  b.opaque_prev = kEditorNoSlot;
  b.opaque_next = up.opaque_first;
  if (up.opaque_first != kEditorNoSlot) c->slots[up.opaque_first].opaque_prev = s;
  up.opaque_first = s;
}
inline void editor_opaque_unlink(EditorCore* c, u32 s, u32 p) {
  EditorBlockSlot& b = c->slots[s];
  if (b.opaque_prev != kEditorNoSlot) c->slots[b.opaque_prev].opaque_next = b.opaque_next;
  else c->slots[p].opaque_first = b.opaque_next;
  if (b.opaque_next != kEditorNoSlot) c->slots[b.opaque_next].opaque_prev = b.opaque_prev;
  b.opaque_prev = b.opaque_next = kEditorNoSlot;
}

// Adds d to the opaque counts of slot s and the slots above it, one step per level: a slot whose
// count leaves 0 joins its parent's list, one whose count drops to 0 leaves it. A code block
// mounting in an item of a list adds 1 to the block, the item and the list, and links the block
// into the item's list and the item into the list's.
inline void editor_opaque_add(EditorCore* c, u32 s, i32 d) {
  while (s != kEditorNoSlot) {
    EditorBlockSlot& b = c->slots[s];
    const u32 was = b.opaque_count;
    IW_ASSERT((i32)was + d >= 0);
    b.opaque_count = (u32)((i32)was + d);
    const u32 p = b.opaque_parent;
    if (p == kEditorNoSlot) return;
    if (!was) editor_opaque_link(c, s, p);
    else if (!b.opaque_count) editor_opaque_unlink(c, s, p);
    s = p;
  }
}

inline void editor_set_opaque(EditorCore* c, u32 s, bool opaque) {
  if (c->slots[s].opaque == opaque) return;
  c->slots[s].opaque = opaque;
  editor_opaque_add(c, s, opaque ? 1 : -1);
}

inline void editor_set_has_code(EditorCore* c, u32 s, bool has_code) {
  EditorBlockSlot& b = c->slots[s];
  if (b.has_code == has_code) return;
  b.has_code = has_code;
  if (has_code) {
    b.code_pos = c->code_slots.len;
    c->code_slots.push(s);
    editor_tick(c->placer);
  } else {
    if (b.code_pos != kEditorNoSlot) {
      const u32 pos = b.code_pos, last = c->code_slots.last();
      c->code_slots.remove_swap(pos);
      if (last != s) c->slots[last].code_pos = pos;
      b.code_pos = kEditorNoSlot;
    }
    b.code_rects.clear();
    b.hl_rects.clear();
  }
}

// Document position immediately before the block currently shown by slot (or -1 if detached/stale).
// Walks slot -> parent -> ... -> top-level row in O(depth) without storing shifting doc positions
// in child component props.
inline i32 editor_slot_pos(const EditorCore* c, u32 slot) {
  if (!c || !c->view.state || slot >= c->slots.len || !c->slots[slot].live) return -1;
  u32 chain[64];
  u32 depth = 0;
  u32 cur = slot;
  while (cur != kEditorNoSlot) {
    if (depth >= IW_COUNT(chain) || cur >= c->slots.len || !c->slots[cur].live) return -1;
    chain[depth++] = cur;
    cur = c->slots[cur].parent;
  }
  const u32 row_slot = chain[depth - 1];
  const u32 row_index = c->slots[row_slot].index;
  const model::Node* doc = c->view.state->doc.get();
  if (row_index == kEditorNoRow || row_index >= (u32)doc->child_count()) return -1;
  i32 pos = doc->content().offset_at((i32)row_index);
  const model::Node* node = doc->child((i32)row_index);
  for (u32 i = depth - 1; i > 0; --i) {
    const u32 pslot = chain[i];
    const u32 cslot = chain[i - 1];
    const u64 ckey = c->slots[cslot].key;
    const Array<u64>& keys = c->slots[pslot].shown.keys;
    if (keys.len != (u32)node->child_count()) return -1;
    i32 found = -1;
    for (u32 k = 0; k < keys.len; ++k) {
      if (keys[k] == ckey) {
        found = (i32)k;
        break;
      }
    }
    if (found < 0) return -1;
    pos += 1 + node->content().offset_at(found);
    node = node->child(found);
  }
  return pos;
}

// Releases slot s: its decoration caches (their hooks' drop), its node before its schema, its
// child keys (keeping their capacity) and drawn marks (their buffer to the spares), its key when
// the key still leads to it, its place among the rows, and its opaque count from the slots above
// it. Its listed children leave its list with it (opaque_parent kEditorNoSlot), so one freed
// after it never reaches the slot once reused.
inline void editor_free_slot(EditorCore* c, u32 s) {
  EditorBlockSlot& b = c->slots[s];
  IW_ASSERT(b.live);
  const u32 hooks = c->decorations.len;
  editor_drop_caches(c->deco_caches, c->decorations, s * hooks, (s + 1) * hooks);
  b.shown.node = model::NodeRef();
  b.shown.schema = model::SchemaRef();
  b.shown.keys.clear();
  editor_drop_drawn(c, b);
  editor_set_has_code(c, s, false);
  if (const u32* found = c->slot_of_key.find(b.key); found && *found == s) c->slot_of_key.remove(b.key);
  if (b.row_pos != kEditorNoSlot) {
    const u32 pos = b.row_pos, last = c->row_slots.last();
    c->row_slots.remove_swap(pos);
    if (last != s) c->slots[last].row_pos = pos;
  }
  if (b.opaque_count && b.opaque_parent != kEditorNoSlot) {
    editor_opaque_unlink(c, s, b.opaque_parent);
    editor_opaque_add(c, b.opaque_parent, -(i32)b.opaque_count);
  }
  for (u32 k = b.opaque_first; k != kEditorNoSlot;) {
    EditorBlockSlot& kid = c->slots[k];
    k = kid.opaque_next;
    kid.opaque_parent = kEditorNoSlot;
    kid.opaque_prev = kid.opaque_next = kEditorNoSlot;
  }
  b.key = 0;
  b.parent = kEditorNoSlot;
  b.index = kEditorNoRow;
  b.row_pos = kEditorNoSlot;
  b.mark_first = 0;
  b.mark_count = 0;
  b.tick = {};
  b.element = {};
  b.text_element = {};
  b.placed = 0;
  b.rendered_frame = 0;
  b.rendered_change = 0;
  b.opaque_count = 0;
  b.opaque_first = b.opaque_next = b.opaque_prev = kEditorNoSlot;
  b.opaque_parent = kEditorNoSlot;
  b.code_pos = kEditorNoSlot;
  b.opaque = false;
  b.has_code = false;
  b.listed = false;
  b.live = false;
  if (c->head_slot == s) c->head_slot = kEditorNoSlot;
  if (c->ime_slot == s) c->ime_slot = kEditorNoSlot;
  if (c->hover_link_slot == s) {
    c->hover_link_slot = kEditorNoSlot;
    c->hover_link_from = c->hover_link_to = -1;
  }
  if (c->hover_slot == s) {
    c->hover_slot = kEditorNoSlot;
    c->hover = {};
  }
  if (c->table_menu_slot == s) c->table_menu_slot = kEditorNoSlot;
  if (c->table_resize.active && c->table_resize.table_slot == s) c->table_resize = {};
  if (c->image_resize.active && c->image_resize.slot == s) c->image_resize = {};
  c->free_slots.push(s);
}

// An owner unmounted (its cleanup: its hooks are gone, so its tick only compares). Its slot is
// the key's, unless a new owner of the key took the key first; a slot already freed (the view
// cleared the registry, a sync dropped a dead row) is not found.
inline void editor_unregister(EditorCore* c, u64 key, const ui::StateHandle<u32>& tick) {
  if (const u32* found = c->slot_of_key.find(key)) {
    const u32 s = *found;
    if (editor_same(c->slots[s].tick, tick)) {
      editor_free_slot(c, s);
      return;
    }
  }
  for (u32 s = 0; s < c->slots.len; ++s) {
    if (c->slots[s].live && editor_same(c->slots[s].tick, tick)) {
      editor_free_slot(c, s);
      return;
    }
  }
}

// A view stops (or starts) showing the editor: no owner of it is mounted, and no decoration cache
// or position waiting for an owner stays.
inline void editor_clear_slots(EditorCore* c) {
  editor_drop_caches(c->deco_caches, c->decorations, 0, c->deco_caches.len);
  c->deco_caches.clear();
  c->deco_waiting.clear();
  c->slots.clear();  // each slot releases its node, then its schema
  c->free_slots.clear();
  c->slot_of_key.clear();
  c->row_slots.clear();
  c->marks.clear();
  c->marked.clear();
  c->marked_next.clear();
  c->placing.clear();
  c->code_slots.clear();
  c->head_slot = kEditorNoSlot;
  c->ime_slot = kEditorNoSlot;
  c->hover_link_slot = kEditorNoSlot;
  c->hover_slot = kEditorNoSlot;
  c->hover_link_from = c->hover_link_to = -1;
  c->hover = {};
  c->table_menu_slot = kEditorNoSlot;
  c->table_resize = {};
  c->image_resize = {};
}

// The slot of the mounted owner showing the textblock around pos, or kEditorNoSlot: pos between
// blocks, its row not mounted, or an owner that has not built the current document's node yet. A
// find_index and a key lookup per level (place_visits counts the levels). *start: where the
// textblock's content starts.
inline u32 editor_owner_at(EditorCore* c, i32 pos, i32* start) {
  const model::Node* doc = c->view.state->doc.get();
  if (pos <= 0 || pos >= doc->content_size()) return kEditorNoSlot;
  const model::Fragment& top = doc->content();
  const model::IndexOffset io = top.find_index(pos);
  if (io.offset == pos) return kEditorNoSlot;
  ++c->place_visits;
  const u32* found = c->slot_of_key.find(c->keys[(u32)io.index]);
  if (!found) return kEditorNoSlot;
  u32 slot = *found;
  const model::Node* node = top.child(io.index);
  i32 local = pos - io.offset - 1;  // from the start of node's content
  while (!node->is_textblock()) {
    const EditorShown& shown = c->slots[slot].shown;
    if (node->is_leaf() || shown.node.get() != node || shown.keys.len != (u32)node->child_count()) return kEditorNoSlot;
    if (local <= 0 || local >= node->content_size()) return kEditorNoSlot;
    const model::IndexOffset in = node->content().find_index(local);
    if (in.offset == local) return kEditorNoSlot;
    found = c->slot_of_key.find(shown.keys[(u32)in.index]);
    if (!found) return kEditorNoSlot;
    slot = *found;
    local -= in.offset + 1;
    node = node->child(in.index);
    ++c->place_visits;
  }
  if (c->slots[slot].shown.node.get() != node) return kEditorNoSlot;
  *start = pos - local;
  return slot;
}

// The slot of the mounted owner showing the block that starts at pos (a textblock, a leaf or a
// container, at any depth), or kEditorNoSlot: no block starts there, its row is not mounted, or an
// owner on the way has not built the current document's node yet. A find_index and a key lookup
// per level, as editor_owner_at.
inline u32 editor_block_owner(EditorCore* c, i32 pos) {
  const model::Node* doc = c->view.state->doc.get();
  if (pos < 0 || pos >= doc->content_size()) return kEditorNoSlot;
  const model::Fragment& top = doc->content();
  const model::IndexOffset io = top.find_index(pos);
  ++c->place_visits;
  const u32* found = c->slot_of_key.find(c->keys[(u32)io.index]);
  if (!found) return kEditorNoSlot;
  u32 slot = *found;
  const model::Node* node = top.child(io.index);
  i32 local = pos - io.offset;  // from the start of node: 0 is node itself
  while (local > 0) {
    const EditorShown& shown = c->slots[slot].shown;
    if (node->is_textblock() || node->is_leaf() || shown.node.get() != node || shown.keys.len != (u32)node->child_count())
      return kEditorNoSlot;
    --local;  // from the start of node's content
    if (local >= node->content_size()) return kEditorNoSlot;
    const model::IndexOffset in = node->content().find_index(local);
    found = c->slot_of_key.find(shown.keys[(u32)in.index]);
    if (!found) return kEditorNoSlot;
    slot = *found;
    local -= in.offset;
    node = node->child(in.index);
    ++c->place_visits;
  }
  if (c->slots[slot].shown.node.get() != node) return kEditorNoSlot;
  return slot;
}

// ---- Marks

inline f32 editor_snap(f32 v, f32 scale) { return floorf(v * scale + 0.5f) / scale; }

// The padding box of a block's owner in its border box: where its marks' boxes lie (absolute
// inset-0) and what its overflow-clip keeps. A code block's 1 px border puts it at (1, 1, w - 1,
// h - 1); a paragraph's is its border box.
inline Rect editor_padding_box(const ui::Element* owner) {
  if (!owner) return {};
  if (!owner->style) return {0, 0, owner->rect.w(), owner->rect.h()};
  return ui::scrollport_local(owner, owner->style->layout);
}

// A mark with no rect yet (its block not laid out, its text not found): hidden, its box and fill
// as large as the block's padding box so the fill stays out of the box.
inline void editor_unplace(EditorMark* m, const ui::Element* owner) {
  const Rect p = editor_padding_box(owner);
  m->hidden = true;
  m->x0 = m->y0 = m->x1 = m->y1 = 0;
  m->px = p.x0, m->py = p.y0;
  m->w = p.x1 - p.x0;
  m->h = p.y1 - p.y0;
}

inline ui::Element* editor_text_owner(const EditorBlockSlot& b) {
  if (!b.live) return nullptr;
  if (b.shown.node && b.shown.node->type->code) {
    if (ui::Element* inner = b.text_element.get()) return inner;
  }
  return b.element.get();
}

inline ui::Element* editor_mark_owner(const EditorBlockSlot& b, const EditorMark& m) {
  if (!b.live) return nullptr;
  const bool inner = m.kind == EditorMarkKind::partial || (m.kind == EditorMarkKind::caret && !m.gap);
  return inner ? editor_text_owner(b) : b.element.get();
}

inline bool editor_caret_rect(EditorCore* c, u32 slot, i32 start, i32 pos, bool upstream, EditorMark* out) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  if (!doc || !doc->runtime || slot >= c->slots.len) return false;
  const EditorBlockSlot& b = c->slots[slot];
  ui::Element* owner = editor_text_owner(b);
  const model::Node* block = b.shown.node.get();
  if (!owner || !block || !block->is_textblock()) return false;
  // The preedit shows in place of [from, to): a caret from its start to its end shows at the input
  // method's caret in it, one after it moves by the difference in bytes (the range is inside one
  // segment). Composing "ka" over "about" (7 to 12), the input method's caret at 1, shows
  // " k|a it".
  const EditorPreedit& pe = c->preedit;
  const bool pre = pe.active && pe.from >= start && pe.from <= start + block->content_size();
  const bool in = pre && pos >= pe.from && pos <= pe.to;
  u32 segment = 0, byte = 0;
  editor_inline_point(block, (in ? pe.from : pos) - start, -1, &segment, &byte, &c->place_visits);
  if (in) {
    byte += pe.caret;
  } else if (pre && pos > pe.to) {
    u32 s_from = 0, b_from = 0;
    editor_inline_point(block, pe.from - start, -1, &s_from, &b_from, &c->place_visits);
    if (segment == s_from) byte = byte - (u32)(pe.to - pe.from) + (u32)pe.text.len();
  }
  ui::Element* seg = owner->first;
  for (u32 n = 0; seg; seg = seg->next)
    if (seg->tag == ui::Tag::Text && n++ == segment) break;
  if (!seg) return false;
  const text::TextLayout* t = doc->runtime->text_of(seg);
  if (!t) return false;
  const text::Caret caret{min(byte, (u32)seg->text.len()), upstream};
  const Rect r = text::text_caret_rect(t, caret);
  const f32 s = doc->scale > 0 ? doc->scale : 1;
  const f32 cw = max(1.0f, floorf(c->caret_width * s + 0.5f)) / s;  // whole device px, as text fields draw it
  const Rect p = editor_padding_box(owner);
  // Whole device px of the window, where the fill paints: a row may sit at a fractional offset
  // (rows 24.5 px tall put every other one half a px down), and a caret snapped in its row would
  // straddle two px rows, blurred.
  const Rect at = ui::element_box(owner, doc).border;
  f32 lx = seg->rect.x0 + r.x0, ly = seg->rect.y0;
  if (t->lines.len) ly += t->lines[min(text::text_line_at(t, caret), t->lines.len - 1)].top;
  // Next to a chip on another visual line, the affinity picks the line: upstream, the end of the
  // chip before the text; downstream, the start of the chip after it.
  const ui::Element* prev = seg->prev;
  const ui::Element* next = seg->next;
  const u32 len = (u32)seg->text.len();
  if (upstream && caret.index == 0 && segment > 0 && prev && prev->tag == ui::Tag::Span && prev->rect.y1 <= ly + 0.5f) {
    lx = prev->rect.x1;
    ly = prev->rect.y0;
  } else if (!upstream && caret.index == len && (!len || seg->text[len - 1] != '\n') && next && next->tag == ui::Tag::Span &&
             next->rect.y0 >= ly + t->line_height - 0.5f) {
    lx = next->rect.x0;
    ly = next->rect.y0;
  }
  const f32 x = editor_snap(at.x0 + clamp(lx, p.x0, max(p.x0, p.x1 - cw)), s) - at.x0;
  const f32 top = at.y0 + ly;
  const f32 y0 = editor_snap(top, s) - at.y0;
  const f32 y1 = editor_snap(top + t->line_height, s) - at.y0;
  *out = EditorMark{.kind = EditorMarkKind::caret,
                    .x0 = x,
                    .y0 = y0,
                    .x1 = x + cw,
                    .y1 = y1,
                    .px = p.x0,
                    .py = p.y0,
                    .w = p.x1 - p.x0,
                    .h = p.y1 - p.y0};
  return true;
}

// A gap cursor's bar: as wide as kEditorGapBarW and as tall as kEditorGapBarH, at the top left of
// its owner's block (the block after the gap) or at its bottom left (bottom: the block before it),
// inside its padding box, on whole device px of the window as the caret. False while the block is
// not laid out.
inline constexpr f32 kEditorGapBarW = 20, kEditorGapBarH = 2;
inline bool editor_gap_rect(EditorCore* c, u32 slot, bool bottom, EditorMark* out) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  const EditorBlockSlot& b = c->slots[slot];
  ui::Element* owner = b.live ? b.element.get() : nullptr;
  if (!doc || !owner) return false;
  const Rect p = editor_padding_box(owner);
  const f32 w = p.x1 - p.x0, h = p.y1 - p.y0;
  if (w <= 0 || h <= 0) return false;
  const f32 s = doc->scale > 0 ? doc->scale : 1;
  const f32 bw = min(kEditorGapBarW, w), bh = min(kEditorGapBarH, h);
  const Rect at = ui::element_box(owner, doc).border;
  const f32 x0 = editor_snap(at.x0 + p.x0, s) - at.x0;
  const f32 y0 = editor_snap(at.y0 + p.y0 + (bottom ? h - bh : 0), s) - at.y0;
  *out = EditorMark{.kind = EditorMarkKind::caret,
                    .gap = true,
                    .x0 = x0,
                    .y0 = y0,
                    .x1 = x0 + bw,
                    .y1 = y0 + bh,
                    .px = p.x0,
                    .py = p.y0,
                    .w = w,
                    .h = h};
  return true;
}

// A frame's rect: the chip at offset `at` of its owner's textblock, or the whole block (at -1).
// False while the block or the chip is not laid out.
inline bool editor_frame_rect(EditorCore* c, u32 slot, i32 at, EditorMark* out) {
  const EditorBlockSlot& b = c->slots[slot];
  const ui::Element* owner = at >= 0 ? editor_text_owner(b) : (b.live ? b.element.get() : nullptr);
  const model::Node* block = b.shown.node.get();
  if (!owner || !block) return false;
  Rect r{0, 0, owner->rect.w(), owner->rect.h()};
  if (at >= 0) {
    if (!block->is_textblock()) return false;
    u32 chip = 0, byte = 0;  // the point before a chip is in the segment before it: the chip's index
    editor_inline_point(block, at, -1, &chip, &byte, &c->place_visits);
    const ui::Element* el = owner->first;
    for (u32 n = 0; el; el = el->next)
      if (el->tag == ui::Tag::Span && n++ == chip) break;
    if (!el) return false;
    r = el->rect;
  }
  const Rect p = editor_padding_box(owner);
  *out = EditorMark{.kind = EditorMarkKind::frame,
                    .at = at,
                    .x0 = r.x0,
                    .y0 = r.y0,
                    .x1 = r.x1,
                    .y1 = r.y1,
                    .px = p.x0,
                    .py = p.y0,
                    .w = p.x1 - p.x0,
                    .h = p.y1 - p.y0};
  return true;
}

// Moves a mark's elements: the box's bottom right corner to the mark's (x1, y1), so it clips to
// the mark's rect, and the fill onto that rect (out of the box when hidden). The box lies at the
// padding box's top left (px, py) before its translation. full: the box moves too (a blink moves
// the fill alone).
inline void editor_mark_apply(EditorCore* c, const EditorMark& m, bool full) {
  if (full) {
    m.box->set_translate(m.x1 - m.px - m.w, m.y1 - m.py - m.h);
    ++c->stats.mark_translates;
  }
  m.fill->set_translate(m.x0 - m.x1 + m.w + (m.hidden ? m.w : 0), m.y0 - m.y1 + m.h);
  ++c->stats.mark_translates;
}

// Shows or hides the head's caret as focus and the blink say: its fill moves into or out of its
// box, without a render. True when it changed.
inline bool editor_caret_show(EditorCore* c) {
  if (c->head_slot == kEditorNoSlot) return false;
  EditorBlockSlot& b = c->slots[c->head_slot];
  if (!b.live || b.placed != c->placer_runs) return false;
  const bool hidden = !(c->focused && c->caret_on);
  for (u32 i = 0; i < b.mark_count; ++i) {
    EditorMark& m = c->marks[b.mark_first + i];
    if (m.kind != EditorMarkKind::caret || m.extra) continue;
    if (m.hidden == hidden) return false;
    m.hidden = hidden;
    if (i < b.drawn.len && b.drawn[i].kind == EditorMarkKind::caret) {
      EditorMark& d = b.drawn[i];
      d.hidden = hidden;
      if (d.bound) editor_mark_apply(c, d, false);
    }
    return true;
  }
  return false;
}

// Shows or hides the carets of a multi selection's other parts as focus says (they do not blink).
inline void editor_extras_show(EditorCore* c) {
  for (u32 s : c->marked) {
    EditorBlockSlot& b = c->slots[s];
    if (!b.live || b.placed != c->placer_runs) continue;
    for (u32 i = 0; i < b.mark_count; ++i) {
      EditorMark& m = c->marks[b.mark_first + i];
      if (m.kind != EditorMarkKind::caret || !m.extra || m.hidden == !c->focused) continue;
      m.hidden = !c->focused;
      if (i < b.drawn.len && b.drawn[i].kind == EditorMarkKind::caret) {
        EditorMark& d = b.drawn[i];
        d.hidden = m.hidden;
        if (d.bound) editor_mark_apply(c, d, false);
      }
    }
  }
}

// The blink: a timer per toggle while focused, never cleared on a move (a state change restarts
// the phase; a timer due before the new toggle finds nothing to change and waits for it).
inline ui::TextInputOptions editor_blink_options(const EditorCore* c) {
  ui::TextInputOptions o;
  o.caret_blink_ms = c->blink_ms;
  o.caret_blink_stop_ms = c->blink_stop_ms;
  return o;
}

inline void editor_blink(EditorCore* c);

inline void editor_blink_arm(EditorCore* c, u64 ns) {
  const ui::Ref<EditorCore> self = c->self;
  c->blink_timer = c->ui->set_timeout(
      [self] {
        if (EditorCore* core = self.ptr()) editor_blink(core);
      },
      (f64)ns * 1e-6);
  c->blink_armed = true;
}

inline void editor_blink(EditorCore* c) {
  c->blink_armed = false;
  if (!c->ui || !c->focused) return;
  const ui::TextInputOptions o = editor_blink_options(c);
  const u64 now = c->ui->now();
  const u64 t = now > c->blink_start ? now - c->blink_start : 0;
  const bool on = ui::caret_opacity_default(o, t) > 0;
  if (on != c->caret_on) {
    c->caret_on = on;
    if (editor_caret_show(c)) ++c->stats.caret_blinks;
  }
  const u64 next = ui::caret_next_default(o, t);
  if (next) editor_blink_arm(c, next > t ? next - t : 1000000);
}

// The phase starts again, shown: at a state change and when the view gains focus.
inline void editor_blink_restart(EditorCore* c) {
  if (!c->ui) return;
  c->blink_start = c->ui->now();
  c->caret_on = true;
  if (!c->focused || c->blink_armed) return;
  const u64 next = ui::caret_next_default(editor_blink_options(c), 0);
  if (next) editor_blink_arm(c, next);
}

inline void editor_focus(EditorCore* c, bool focused) {
  c->focused = focused;
  if (focused) editor_blink_restart(c);
  editor_caret_show(c);
  editor_extras_show(c);
}

inline Rect editor_in_view(EditorCore* c, u32 slot, Rect r, bool outer) {
  const ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* owner = nullptr;
  if (slot < c->slots.len && c->slots[slot].live)
    owner = outer ? c->slots[slot].element.get() : editor_text_owner(c->slots[slot]);
  ui::Element* root = c->root.get();
  if (!doc || !owner || !root) return {};
  const Rect o = ui::element_box(owner, doc).border, v = ui::element_box(root, doc).border;
  const f32 dx = o.x0 - v.x0, dy = o.y0 - v.y0;
  return {r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy};
}

inline Rect editor_clip_in_view(EditorCore* c, u32 slot, bool outer) {
  const ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* owner = nullptr;
  if (slot < c->slots.len && c->slots[slot].live)
    owner = outer ? c->slots[slot].element.get() : editor_text_owner(c->slots[slot]);
  ui::Element* root = c->root.get();
  if (!doc || !owner || !root) return {};
  const Rect clip = ui::element_box(owner, doc).clip, v = ui::element_box(root, doc).border;
  if (clip.x1 <= clip.x0 || clip.y1 <= clip.y0) return {};
  return {clip.x0 - v.x0, clip.y0 - v.y0, clip.x1 - v.x0, clip.y1 - v.y0};
}

inline Rect editor_selection_bounds(EditorCore* c) {
  const ui::Document* doc = c && c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c ? c->root.get() : nullptr;
  if (!doc || !root || !c->view.state) return {};
  const model::Selection& sel = c->view.state->selection;
  if (sel.empty()) return {};
  const Rect vb = ui::element_box(root, doc).border;
  const f32 vw = vb.x1 - vb.x0;
  const f32 vh = vb.y1 - vb.y0;
  if (vw <= 0.0f || vh <= 0.0f) return {};

  bool has = false;
  Rect u{};
  auto add = [&](const Rect& r) {
    if (r.y1 <= r.y0 || r.y1 <= 0.0f || r.y0 >= vh) return;
    if (r.x1 <= 0.0f || r.x0 >= vw) return;
    const Rect cl{max(0.0f, r.x0), max(0.0f, r.y0), min(vw, r.x1), min(vh, r.y1)};
    if (cl.y1 <= cl.y0) return;
    if (!has) {
      u = cl;
      has = true;
    } else {
      u.x0 = min(u.x0, cl.x0);
      u.y0 = min(u.y0, cl.y0);
      u.x1 = max(u.x1, cl.x1);
      u.y1 = max(u.y1, cl.y1);
    }
  };

  for (u32 s = 0; s < c->slots.len; ++s) {
    const EditorBlockSlot& b = c->slots[s];
    if (!b.live || b.drawn.len == 0) continue;
    for (const EditorMark& m : b.drawn) {
      if (m.look != 0) continue;
      if (m.kind == EditorMarkKind::partial) {
        add(editor_in_view(c, s, {m.x0, m.y0, m.x1, m.y1}, false));
      } else if (m.kind == EditorMarkKind::full) {
        if (ui::Element* el = b.element.get()) {
          const Rect eb = ui::element_box(el, doc).border;
          add({eb.x0 - vb.x0, eb.y0 - vb.y0, eb.x1 - vb.x0, eb.y1 - vb.y0});
        }
      }
    }
  }
  if (has) return u;

  const i32 size = c->view.state->doc->content_size();
  auto add_pos = [&](i32 pos) {
    if (pos < 0 || pos > size) return;
    i32 start = 0;
    const u32 slot = editor_owner_at(c, pos, &start);
    EditorMark m;
    if (slot != kEditorNoSlot && editor_caret_rect(c, slot, start, pos, false, &m))
      add(editor_in_view(c, slot, {m.x0, m.y0, m.x1, m.y1}, false));
  };
  add_pos(sel.from());
  add_pos(sel.to());
  return has ? u : Rect{};
}

// The mark the state's selection puts in `block` while the placer has not run for that state: a
// hidden caret at its cursor or gap cursor (the placer moves it into place after layout), a frame
// on its selected node. False when it puts none there. Blocks compare by node: a node shown twice
// (a table's identical cells) predicts in both, and the placer redraws the one it is not in.
inline bool editor_predict_mark(const model::Selection& sel, const model::Node* block, EditorMark* m) {
  if (const model::ResolvedPos* cur = sel.cursor()) {
    if (cur->parent() != block) return false;
  } else if (sel.is_gap()) {
    const model::ResolvedPos& h = sel.head_pos();
    const model::Node* after = h.child_after();
    if ((after ? after : h.child_before()) != block) return false;
    m->gap = true;
  } else if (const model::Node* node = sel.node()) {
    const model::ResolvedPos& from = sel.from_pos();
    m->kind = EditorMarkKind::frame;
    if (node == block) return true;
    m->at = from.pos - from.start();
    return node->is_inline() && from.parent() == block;
  } else {
    return false;
  }
  m->kind = EditorMarkKind::caret;
  m->hidden = true;
  return true;
}

// The owner of slot s drew a range's marks (full, partial, covered) and the state's selection is one
// range that still reaches the row s is in (the row itself, or the one holding a nested block), as
// the placer finds the rows a range reaches (editor_place_range): s draws them again while the
// placer has not run for the state. Bold toggled over the selected "two" in "one two three" renders
// the row once: the placer then moves the kept rect, or renders the row again if the range's marks
// there changed in kind or count. O(depth + log rows), no allocation.
inline bool editor_range_stays(EditorCore* c, u32 s) {
  const Array<EditorMark>& drawn = c->slots[s].drawn;
  if (!drawn.len || c->preedit.active) return false;  // a preedit over the range shows a caret
  for (const EditorMark& m : drawn)
    if (m.kind != EditorMarkKind::full && m.kind != EditorMarkKind::partial && m.kind != EditorMarkKind::covered) return false;
  const model::Selection& sel = c->view.state->selection;
  if (sel.is_multi() || sel.cursor() || sel.is_gap() || sel.is_node() || sel.range_count() != 1) return false;
  u32 row = s;
  while (c->slots[row].parent != kEditorNoSlot) row = c->slots[row].parent;
  const u32 index = c->slots[row].index;
  const model::Node* doc = c->view.state->doc.get();
  const model::SelRange r = sel.range(0);
  const i32 from = max(r.from, 0), to = min(r.to, doc->content_size());
  if (index == kEditorNoRow || from >= to) return false;
  const model::IndexOffset a = doc->content().find_index(from), z = doc->content().find_index(to);
  return (i32)index >= a.index && (i32)index <= (z.offset == to ? z.index - 1 : z.index);
}

// The marks the owner of `block` draws, kept in its slot's drawn marks: the placer's when they are
// as new as the state, else what the state predicts for the block (editor_predict_mark), else the
// range marks it drew while the range stays (editor_range_stays). A drawn mark keeping its kind and
// node keeps its component (or ring) and its rect, which the placer moves.
inline u32 editor_draw(EditorCore* c, u32 slot, const model::Node* block) {
  EditorBlockSlot& b = c->slots[slot];
  EditorMark predicted;
  const EditorMark* want = nullptr;
  u32 n = 0;
  if (b.placed == c->placer_runs && c->placed_changes == c->changes) {
    want = c->marks.data + b.mark_first;
    n = b.mark_count;
  } else if (editor_predict_mark(c->view.state->selection.main(), block, &predicted)) {
    predicted.look = editor_mark_look(c, block, predicted);
    want = &predicted;
    n = 1;
  } else if (editor_range_stays(c, slot)) {
    want = b.drawn.data;  // each compares the same as itself below: kept as drawn
    n = b.drawn.len;
  }
  Array<EditorMark>& drawn = b.drawn;
  if (n && !drawn.cap && c->spare_drawn.len) {
    drawn = move(c->spare_drawn.last());
    c->spare_drawn.pop();
  }
  for (u32 i = 0; i < n; ++i) {
    if (i < drawn.len && editor_mark_same(drawn[i], want[i])) {
      EditorMark& d = drawn[i];
      if (!d.bound) {
        d.hidden = want[i].hidden;
        d.x0 = want[i].x0, d.y0 = want[i].y0, d.x1 = want[i].x1, d.y1 = want[i].y1;
        d.px = want[i].px, d.py = want[i].py;
        d.w = want[i].w, d.h = want[i].h;
      }
      continue;
    }
    EditorMark m = want[i];
    m.bound = false;
    m.box = {};
    m.fill = {};
    if (i < drawn.len) drawn[i] = m;
    else drawn.push(m);
  }
  drawn.resize(n);
  if (!n) editor_drop_drawn(c, b);
  if (n && !b.listed) {
    c->marked.push(slot);
    b.listed = true;
  }
  return n;
}

// A mark component bound its elements (at: its slot, its index in the slot's drawn marks and its
// kind): they move with the placer from now on. A mark the placer has not placed yet hides.
inline void editor_mark_bind(EditorCore* c, const ui::detail::PaintRef& box, const ui::detail::PaintRef& fill, u64 at) {
  const u32 slot = (u32)at, index = (u32)(at >> 32) & 0xFFFF;
  if (slot >= c->slots.len) return;
  EditorBlockSlot& b = c->slots[slot];
  if (!b.live || index >= b.drawn.len || (u64)b.drawn[index].kind != at >> 48) return;
  EditorMark& m = b.drawn[index];
  m.box = box;
  m.fill = fill;
  m.bound = true;
  if (m.w == 0) editor_unplace(&m, editor_mark_owner(b, m));
  editor_mark_apply(c, m, true);
}

// A caret or selection mark: a box clipping to its block's size and a fill as large, both moved
// by translation. The box paints nothing (invisible); the part of its fill inside it shows. A
// selection rect paints under the block's text, in the selection's color. A plugin's classes
// (editor_hooks.h) replace the fill's color; another look binds the new mark.
inline ui::Node* editor_mark(ui::Ui& ui, const EditorMarkProps& p) {
  const ui::detail::PaintRef box = ui::use_ref(ui);
  const ui::detail::PaintRef fill = ui::use_ref(ui);
  const ui::Ref<EditorCore> core = p.core;
  const u64 at = (u64)p.slot | (u64)p.index << 32 | (u64)p.kind << 48;
  ui.use_layout_effect(
      [core, box, fill, at] {
        if (EditorCore* c = core.ptr()) editor_mark_bind(c, box, fill, at);
      },
      at, p.look);
  EditorCore* c = core.ptr();
  if (c) ++c->stats.mark_renders;
  const bool rect = p.kind == EditorMarkKind::partial;
  const Str clip = rect ? Str("invisible pointer-events-none absolute inset-0 -z-10 overflow-clip")
                        : Str("invisible pointer-events-none absolute inset-0 overflow-clip");
  Str ink = rect ? Str("visible h-full w-full bg-(--iw-sel)") : Str("visible h-full w-full bg-foreground");
  if (c && p.look && p.slot < c->slots.len) {
    const Str look = editor_look(c, p.kind, c->slots[p.slot].shown.node.get());
    if (!look.empty()) ink = ui.fmt("visible h-full w-full %.*s", (int)look.len(), look.ptr);
  }
  return ui.div(clip, ui.div(ink)->ref(fill)->aria("hidden", "true"))->ref(box)->aria("hidden", "true");
}

// The owner renders again for marks of other kinds or count. Twice in a frame (it rendered, then
// layout moved the marks elsewhere): a relayout the frame pays for (EditorStats::sel_relayouts).
inline void editor_redraw(EditorCore* c, const EditorBlockSlot& b, u64 frame) {
  if (b.rendered_frame == frame) ++c->stats.sel_relayouts;
  editor_tick(b.tick);
}

// Adds mark m to slot's marks of placer run `run`. The run collects its marks in placing as the
// selection's parts reach their owners, then groups them by owner (editor_sort_marks).
inline void editor_push_mark(EditorCore* c, u32 slot, const EditorMark& m, u64 run) {
  EditorBlockSlot& b = c->slots[slot];
  if (b.placed != run) {
    b.placed = run;
    b.mark_count = 0;
    c->marked_next.push(slot);
  }
  ++b.mark_count;
  EditorPlacing& p = c->placing.push(EditorPlacing{.slot = slot, .reserved = 0, .mark = m});
  p.mark.look = editor_mark_look(c, b.shown.node.get(), m);
}

// Groups the run's marks by owner, each owner's in the order it got them: an owner's marks are
// marks[mark_first, + mark_count).
inline void editor_sort_marks(EditorCore* c) {
  u32 n = 0;
  for (u32 s : c->marked_next) {
    EditorBlockSlot& b = c->slots[s];
    b.mark_first = n;
    n += b.mark_count;
    b.mark_count = 0;
  }
  c->marks.resize(n);
  for (const EditorPlacing& p : c->placing) {
    EditorBlockSlot& b = c->slots[p.slot];
    c->marks[b.mark_first + b.mark_count++] = p.mark;
  }
  c->placing.clear();
}

// A caret mark's visibility: the main part's blinks while focused, another part's shows while
// focused.
inline void editor_caret_mark(EditorCore* c, EditorMark* m, bool main, bool placed) {
  m->kind = EditorMarkKind::caret;
  m->extra = !main;
  m->hidden = !placed || !c->focused || (main && !c->caret_on);
}

// A gap cursor: a caret mark, the bar at the top of the block after the gap, or at the bottom of
// the block before it when the gap ends its parent. The main part's bar blinks as the caret.
inline void editor_place_gap(EditorCore* c, const model::Selection& sel, bool main, u64 run) {
  const model::ResolvedPos& head = sel.head_pos();
  u32 owner = kEditorNoSlot;
  bool bottom = false;
  if (head.child_after()) {
    owner = editor_block_owner(c, head.pos);
  } else if (const model::Node* before = head.child_before()) {
    owner = editor_block_owner(c, head.pos - before->node_size());
    bottom = true;
  }
  if (owner == kEditorNoSlot) return;
  EditorMark m;
  const bool placed = editor_gap_rect(c, owner, bottom, &m);
  if (main) {
    ++c->stats.caret_placements;
    if (placed) {
      c->head_slot = owner;
      c->head_mark = m;
    }
  } else if (!placed) {
    return;
  }
  if (!placed) {
    editor_unplace(&m, c->slots[owner].element.get());
    m.gap = true;
  }
  editor_caret_mark(c, &m, main, placed);
  editor_push_mark(c, owner, m, run);
}

// The view composes over sel (the main part): its preedit replaces sel's text or chip, so a caret
// shows in it instead of the range's rects or the chip's frame, as text fields show one.
inline bool editor_composing_over(const EditorCore* c, const model::Selection& sel) {
  const EditorPreedit& pe = c->preedit;
  return c->view.composing && pe.active && (sel.is_text() || sel.is_node()) && pe.from == sel.from() && pe.to == sel.to();
}

// A text or node selection's head: the main part's caret rect (the head's, which moves read; kind
// none on a range or a node selection, which show no caret) and a cursor's caret mark. Composing
// over the main part, its caret mark too.
inline void editor_place_head(EditorCore* c, const model::Selection& sel, bool main, u64 run) {
  const bool cursor = sel.cursor() != nullptr || (main && editor_composing_over(c, sel));
  if (!main && !cursor) return;
  i32 start = 0;
  const u32 owner = editor_owner_at(c, sel.head(), &start);
  if (owner == kEditorNoSlot) return;
  EditorMark m;
  const bool placed = editor_caret_rect(c, owner, start, sel.head(), main && c->head_upstream, &m);
  if (main) {
    ++c->stats.caret_placements;
    if (placed) {
      c->head_slot = owner;
      c->head_mark = m;
      if (!cursor) c->head_mark.kind = EditorMarkKind::none;
    }
  }
  if (!cursor || (!main && !placed)) return;
  if (!placed) editor_unplace(&m, editor_text_owner(c->slots[owner]));
  editor_caret_mark(c, &m, main, placed);
  editor_push_mark(c, owner, m, run);
}

// A node selection: a frame on the selected chip, in its textblock's owner, or on the selected
// block, in the block's own owner.
inline void editor_place_frame(EditorCore* c, const model::Selection& sel, u64 run) {
  const model::Node* node = sel.node();
  if (!node) return;
  u32 owner = kEditorNoSlot;
  i32 at = -1;
  if (node->is_inline()) {
    i32 start = 0;
    owner = editor_owner_at(c, sel.from(), &start);
    at = sel.from() - start;
  } else {
    owner = editor_block_owner(c, sel.from());
  }
  if (owner == kEditorNoSlot) return;
  EditorMark m;
  if (!editor_frame_rect(c, owner, at, &m)) editor_unplace(&m, c->slots[owner].element.get());
  m.kind = EditorMarkKind::frame;
  m.at = at;
  m.hidden = false;
  editor_push_mark(c, owner, m, run);
}

// The rects of range [from, to) in the textblock `slot` shows, its content [cs, cs + size): per
// visual line the hull of the text and chips it covers, from the left edge when the range comes
// from the line before and to the right edge when it goes on past the line's end, from the line
// before's rect down (no gap between lines); full lines merge. They reach the box's top when the
// range starts before the block and its bottom when it ends after it. Edges are the padding box's
// (editor_padding_box): in a code block they keep off its 1 px border. The chips the range selects
// get a covered mark. While the layout cannot say (a preedit shows in the block), one hidden rect.
inline void editor_place_partial(EditorCore* c, u32 slot, const model::Node* block, i32 cs, i32 from, i32 to, u64 run) {
  const i32 ce = cs + block->content_size();
  const i32 a = max(from, cs), z = min(to, ce);
  const bool before = from < cs;
  const bool after = to > ce;
  if (a > z || (a == z && !after)) return;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* owner = editor_text_owner(c->slots[slot]);
  // The lines of the range's ends; without chips, the ones between are not read (see below).
  const EditorLineWant ends[] = {{.pos = a}, {.pos = z, .upstream = true}};
  if (!doc || !owner || !editor_line_items(c, slot, cs, {ends, 2})) {
    EditorMark m{.kind = EditorMarkKind::partial};
    editor_unplace(&m, owner);
    editor_push_mark(c, slot, m, run);
    return;
  }
  const Rect p = editor_padding_box(owner);
  Array<Rect>& out = c->sel_rects;  // the line rects, then text_selection_rects' scratch after them
  out.clear();
  i32 chip_first = -1, chip_last = -1;
  bool painted = false;  // the line before has a rect: out.last()
  const u32 n = c->items.len;
  for (u32 i = 0, j = 0; i < n; i = j) {
    const u32 group = c->items[i].group;
    const i32 gfrom = c->items[i].from;
    i32 gto = gfrom;
    f32 gy0 = c->items[i].y0, gy1 = c->items[i].y1, gx1 = c->items[i].x1;
    f32 sx0 = 0, sx1 = 0;
    bool span = false;
    for (j = i; j < n && c->items[j].group == group; ++j) {
      const EditorLineItem& it = c->items[j];
      gto = max(gto, it.to);
      gy0 = min(gy0, it.y0);
      gy1 = max(gy1, it.y1);
      gx1 = max(gx1, it.x1);
      f32 x0 = 0, x1 = 0;
      bool hit = false;
      if (it.chip) {
        if (a > it.from || it.to > z) continue;
        hit = true;
        x0 = it.x0;
        x1 = it.x1;
        if (chip_first < 0) chip_first = it.from - cs;
        chip_last = it.from - cs;
      } else {
        const i32 lo = max(a, it.from), hi = min(z, it.to);
        const text::TextLayout* t = lo < hi ? doc->runtime->text_of(it.el) : nullptr;
        if (!t) continue;
        const u32 mark = out.len;
        text::text_selection_rects(t, (u32)(lo - it.base), (u32)(hi - it.base), &out);
        for (u32 r = mark; r < out.len; ++r) {
          const f32 rx0 = it.el->rect.x0 + out[r].x0, rx1 = it.el->rect.x0 + out[r].x1;
          x0 = hit ? min(x0, rx0) : rx0;
          x1 = hit ? max(x1, rx1) : rx1;
          hit = true;
        }
        out.resize(mark);
      }
      if (!hit) continue;
      sx0 = span ? min(sx0, x0) : x0;
      sx1 = span ? max(sx1, x1) : x1;
      span = true;
    }
    // The range goes on past the line's end: past its break (the next line starts after it) or
    // across its wrap (the next line starts where it ends), or after the block on its last line.
    bool passes = after;
    if (group + 1 < c->item_lines) {
      const i32 gnext = j < n && c->items[j].group == group + 1 ? c->items[j].from : c->items[j - 1].next;
      passes = gnext > gto ? a <= gto && z >= gnext : a < gto && z > gto;
    }
    if (!span && !passes) {
      painted = false;
      continue;
    }
    Rect r;
    r.x0 = before || a < gfrom ? p.x0 : span ? sx0 : gx1;
    r.x1 = passes ? p.x1 : sx1;
    r.y0 = painted ? out.last().y1 : gy0;
    r.y1 = max(gy1, r.y0);
    if (painted && r.x0 == p.x0 && r.x1 == p.x1 && out.last().x0 == p.x0 && out.last().x1 == p.x1) out.last().y1 = r.y1;
    else out.push(r);
    painted = true;
    // The lines a listing without chips leaves out, between the range's first and last: covered
    // from edge to edge, down to the next listed one. In "line 1" to "line 2000" from "li|ne 10" to
    // "li|ne 1990", lines 11 to 1989 are one rect.
    if (passes && j < n && c->items[j].group > group + 1) {
      const EditorLineItem& nx = c->items[j];
      const text::TextLayout* t = doc->runtime->text_of(nx.el);
      if (t && nx.line > 0 && nx.line <= t->lines.len) {
        const f32 y1 = max(nx.el->rect.y0 + t->lines[nx.line - 1].top + t->line_height, out.last().y1);
        if (out.last().x0 == p.x0 && out.last().x1 == p.x1) out.last().y1 = y1;
        else out.push({p.x0, out.last().y1, p.x1, y1});
      }
    }
  }
  if (out.len && before) out[0].y0 = p.y0;
  if (out.len && after) out.last().y1 = p.y1;
  // Whole device px of the window, as the caret; inside the box, which clips the fill.
  const Rect at = ui::element_box(owner, doc).border;
  const f32 s = doc->scale > 0 ? doc->scale : 1;
  for (const Rect& r : out) {
    const f32 x0 = clamp(editor_snap(at.x0 + r.x0, s) - at.x0, p.x0, p.x1);
    const f32 x1 = clamp(editor_snap(at.x0 + r.x1, s) - at.x0, x0, p.x1);
    const f32 y0 = clamp(editor_snap(at.y0 + r.y0, s) - at.y0, p.y0, p.y1);
    const f32 y1 = clamp(editor_snap(at.y0 + r.y1, s) - at.y0, y0, p.y1);
    editor_push_mark(c, slot,
                     EditorMark{.kind = EditorMarkKind::partial,
                                .x0 = x0,
                                .y0 = y0,
                                .x1 = x1,
                                .y1 = y1,
                                .px = p.x0,
                                .py = p.y0,
                                .w = p.x1 - p.x0,
                                .h = p.y1 - p.y0},
                     run);
  }
  out.clear();
  if (chip_first >= 0)
    editor_push_mark(c, slot, EditorMark{.kind = EditorMarkKind::covered, .at = chip_first, .end = chip_last}, run);
}

// A full mark's overlay paints under its block's content, so the blocks in it that paint their own
// background (editor_opaque) get a full mark of their own: a code block in a covered list item or
// quote. The walk steps only through the child slots whose opaque_count is not 0, down to those
// blocks (EditorStats::opaque_steps): none under a list of 2,000 paragraphs, the item and the
// block for one code block in item 1,000, whatever the code blocks mounted elsewhere.
inline void editor_place_opaque(EditorCore* c, u32 slot, u64 run) {
  for (u32 s = c->slots[slot].opaque_first; s != kEditorNoSlot; s = c->slots[s].opaque_next) {
    ++c->stats.opaque_steps;
    if (c->slots[s].opaque) editor_push_mark(c, s, EditorMark{.kind = EditorMarkKind::full}, run);
    editor_place_opaque(c, s, run);
  }
}

// The part of range [from, to) in the block `slot` shows (node, at pos): a full mark when the
// range covers the block, a leaf it touches or a container's whole content (and one for each
// block painting its own background in it); rects in a textblock it covers in part; else the
// range passes on to the container's children with mounted owners.
inline void editor_place_block(EditorCore* c, u32 slot, const model::Node* node, i32 pos, i32 from, i32 to, u64 run) {
  ++c->place_visits;
  const EditorBlockSlot& b = c->slots[slot];
  if (!b.live || b.shown.node.get() != node) return;
  const i32 end = pos + node->node_size();
  if ((from <= pos && end <= to) || node->is_leaf() || (!node->is_textblock() && from <= pos + 1 && end - 1 <= to)) {
    editor_push_mark(c, slot, EditorMark{.kind = EditorMarkKind::full}, run);
    editor_place_opaque(c, slot, run);
    return;
  }
  if (node->is_textblock()) {
    editor_place_partial(c, slot, node, pos + 1, from, to, run);
    return;
  }
  const Array<u64>& keys = b.shown.keys;
  if (keys.len != (u32)node->child_count()) return;
  const i32 cs = pos + 1;
  const i32 lo = max(from, cs) - cs, hi = min(to, end - 1) - cs;
  if (lo >= hi) return;
  const model::Fragment& content = node->content();
  const model::IndexOffset first = content.find_index(lo), z = content.find_index(hi);
  const i32 last = z.offset == hi ? z.index - 1 : z.index;
  i32 at = cs + first.offset;
  for (i32 i = first.index; i <= last; ++i) {
    const model::Node* child = content.child(i);
    if (const u32* s = c->slot_of_key.find(keys[(u32)i])) editor_place_block(c, *s, child, at, from, to, run);
    at += child->node_size();
  }
}

// A range [from, to): its marks in the rendered rows it reaches (editor_place_block). A row
// scrolling in mounts its owner, which ticks the placer.
inline void editor_place_range(EditorCore* c, i32 from, i32 to, u64 run) {
  const model::Node* doc = c->view.state->doc.get();
  from = max(from, 0);
  to = min(to, doc->content_size());
  if (from >= to) return;
  const model::Fragment& top = doc->content();
  const model::IndexOffset a = top.find_index(from), z = top.find_index(to);
  const ui::IndexRange rows = c->layout.rendered();
  const i32 first = max(a.index, (i32)rows.start);
  const i32 last = min(min(z.offset == to ? z.index - 1 : z.index, (i32)rows.end - 1), (i32)c->keys.len - 1);
  if (first > last) return;
  i32 pos = top.offset_at(first);
  for (i32 i = first; i <= last; ++i) {
    const model::Node* node = top.child(i);
    if (const u32* s = c->slot_of_key.find(c->keys[(u32)i])) editor_place_block(c, *s, node, pos, from, to, run);
    pos += node->node_size();
  }
}

// One part of the selection: a gap cursor's bar; a cell selection's selected cells; a head (its
// caret on a cursor); a node selection's frame; a range's rects (a custom selection covers one or
// more ranges).
inline void editor_place_part(EditorCore* c, const model::Selection& sel, bool main, u64 run) {
  if (sel.is_gap()) {
    editor_place_gap(c, sel, main, run);
    return;
  }
  if (model::is_cell_selection(sel)) {
    Array<model::SelectedCell> cells;
    model::selected_cells(sel, cells);
    for (const model::SelectedCell& sc : cells) {
      const u32 owner = editor_block_owner(c, sc.pos);
      if (owner == kEditorNoSlot) continue;
      editor_push_mark(c, owner, EditorMark{.kind = EditorMarkKind::full}, run);
      editor_place_opaque(c, owner, run);
    }
    if (main) {
      const u32 head_owner = editor_block_owner(c, sel.head());
      if (head_owner != kEditorNoSlot) {
        if (ui::Element* el = c->slots[head_owner].element.get()) {
          c->head_slot = head_owner;
          c->head_mark = {};
          c->head_mark.kind = EditorMarkKind::none;
          c->head_mark.x0 = 0;
          c->head_mark.y0 = 0;
          c->head_mark.x1 = el->rect.w();
          c->head_mark.y1 = el->rect.h();
        }
      }
    }
    return;
  }
  editor_place_head(c, sel, main, run);
  if (sel.cursor() || (main && editor_composing_over(c, sel))) return;
  if (sel.is_node()) {
    editor_place_frame(c, sel, run);
    return;
  }
  for (u32 i = 0; i < sel.range_count(); ++i) {
    const model::SelRange r = sel.range(i);
    editor_place_range(c, r.from, r.to, run);
  }
}

// Records the marks of the current selection, their rects from the layout: the main part's (a
// caret mark in the head's owner when it is a cursor, a bar for a gap cursor, a frame for a node
// selection, rects for a range, which hides the caret as text fields do), then the other parts'.
// Owners whose marks keep their kinds, nodes and count get them moved; others render again. Owners
// that held marks and hold none now drop them.
inline void editor_place_marks(EditorCore* c) {
  const u64 run = ++c->placer_runs;
  c->placed_changes = c->changes;
  const bool head_changed = c->changes != c->blink_changes || c->preedit.serial != c->blink_preedit;
  if (head_changed) {
    c->blink_changes = c->changes;
    c->blink_preedit = c->preedit.serial;
    editor_blink_restart(c);
  }
  c->marks.clear();
  c->placing.clear();
  c->marked_next.clear();
  c->head_slot = kEditorNoSlot;
  c->ime_slot = kEditorNoSlot;
  const model::Selection& sel = c->view.state->selection;
  editor_place_part(c, sel.main(), true, run);
  if (sel.is_multi())
    for (u32 i = 0; i < sel.part_count(); ++i)
      if (i != sel.primary()) editor_place_part(c, sel.part(i), false, run);
  // The candidate window's caret: the input method's in the preedit.
  if (const EditorPreedit& pe = c->preedit; pe.active) {
    i32 start = 0;
    const u32 owner = editor_owner_at(c, pe.from, &start);
    if (owner != kEditorNoSlot && editor_caret_rect(c, owner, start, pe.from, false, &c->ime_mark)) {
      c->ime_slot = owner;
      if (c->hover_slot == owner) editor_hover_clear(c);
    }
  }
  editor_sort_marks(c);
  const ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  const u64 frame = doc ? doc->frame : 0;
  for (u32 s : c->marked_next) {
    EditorBlockSlot& b = c->slots[s];
    b.listed = true;
    const EditorMark* want = c->marks.data + b.mark_first;
    // A drawn mark keeping its kind and nodes keeps its component, which moves now; the owner
    // renders again for the others (a rect more or less, another kind), keeping the moved ones.
    bool same = b.drawn.len == b.mark_count;
    for (u32 i = 0; i < min(b.drawn.len, b.mark_count); ++i) {
      EditorMark& d = b.drawn[i];
      const EditorMark& m = want[i];
      if (!editor_mark_same(d, m)) {
        same = false;
        continue;
      }
      const bool moved = d.x0 != m.x0 || d.y0 != m.y0 || d.x1 != m.x1 || d.y1 != m.y1 || d.px != m.px || d.py != m.py ||
                         d.w != m.w || d.h != m.h;
      const bool shown = d.hidden != m.hidden;
      d.hidden = m.hidden;
      d.x0 = m.x0, d.y0 = m.y0, d.x1 = m.x1, d.y1 = m.y1;
      d.px = m.px, d.py = m.py;
      d.w = m.w, d.h = m.h;
      if (d.bound && (moved || shown)) editor_mark_apply(c, d, moved);
    }
    if (!same) editor_redraw(c, b, frame);
  }
  for (u32 s : c->marked) {
    EditorBlockSlot& b = c->slots[s];
    if (!b.live || b.placed == run) continue;
    b.placed = run;
    b.mark_count = 0;
    b.listed = false;
    if (b.drawn.len) editor_redraw(c, b, frame);
  }
  swap(c->marked, c->marked_next);
  // Keep typing caret / active table cell horizontally visible inside scrollable containers.
  if (head_changed && c->head_slot != kEditorNoSlot && !c->head_mark.gap && c->head_slot < c->slots.len) {
    const EditorBlockSlot& hb = c->slots[c->head_slot];
    if (hb.live && hb.shown.node && hb.shown.node->type->code) {
      ui::Element* text_el = hb.text_element.get();
      ui::Element* sc = text_el ? text_el->parent : nullptr;
      if (sc) {
        const Rect sp = editor_padding_box(sc);
        const f32 sw = sp.x1 - sp.x0;
        const f32 cw = text_el->rect.w();
        if (sw > 0 && cw > sw) {
          const f32 max_sx = cw - sw;
          f32 sx = clamp(sc->scroll().x, 0.0f, max_sx);
          const f32 pad = 16.0f;
          if (c->head_mark.x0 - pad < sx) sx = max(0.0f, c->head_mark.x0 - pad);
          else if (c->head_mark.x1 + pad > sx + sw) sx = min(max_sx, c->head_mark.x1 + pad - sw);
          if (sx != sc->scroll().x) {
            sc->set_scroll({sx, sc->scroll().y});
            if (c->on_scroll) {
              Fn<void()> fn = c->on_scroll;
              fn();
            }
          }
        }
      }
    } else if (hb.live && doc) {
      ui::Element* target = editor_text_owner(hb);
      if (!target) target = hb.element.get();
      ui::Element* sc = nullptr;
      for (ui::Element* a = target ? target->parent : nullptr; a && a != c->root.get(); a = a->parent) {
        const ui::Attr* sa = ui::find_attr(a, "data-slot");
        if (sa && sa->value == Str("table-scroll")) {
          sc = a;
          break;
        }
      }
      if (sc) {
        const Rect sp = ui::element_box(sc, doc).padding;
        const f32 sw = sp.x1 - sp.x0;
        const f32 cw = sc->scroll_size().x;
        if (sw > 0 && cw > sw + 0.5f) {
          const Rect tb = ui::element_box(target, doc).border;
          const f32 cur_sx = sc->scroll().x;
          const f32 mx0 = (tb.x0 + c->head_mark.x0) - sp.x0 + cur_sx;
          const f32 mx1 = (tb.x0 + c->head_mark.x1) - sp.x0 + cur_sx;
          const f32 max_sx = cw - sw;
          f32 sx = clamp(cur_sx, 0.0f, max_sx);
          const f32 pad = 16.0f;
          if (mx0 - pad < sx) sx = max(0.0f, mx0 - pad);
          else if (mx1 + pad > sx + sw) sx = min(max_sx, mx1 + pad - sw);
          if (fabsf(sx - cur_sx) > 0.5f) {
            sc->set_scroll({sx, sc->scroll().y});
            if (c->on_scroll) {
              Fn<void()> fn = c->on_scroll;
              fn();
            }
          }
        }
      }
    }
  }
}

// The owners of the positions waiting since a change (editor_deco_changed) have built the current
// nodes by now: those that did not render since that change render again (the item of a list
// whose other item changed), the others rendered with the new state already.
inline void editor_deco_resolve(EditorCore* c) {
  for (const i32 pos : c->deco_waiting) {
    i32 start = 0;
    const u32 slot = editor_owner_at(c, pos, &start);
    if (slot != kEditorNoSlot && c->slots[slot].rendered_change < c->deco_waiting_change) editor_tick(c->slots[slot].tick);
  }
  c->deco_waiting.clear();
}

// Measures background pill rects for inline `code` marks in mounted textblocks that contain them.
// Zero cost when no mounted textblock has inline code.
inline void editor_place_code_pills(EditorCore* c) {
  if (!c->code_slots.len) return;
  const ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  if (!doc || !doc->runtime) return;
  const u64 frame = doc->frame;
  Array<Rect>& next_code = c->code_scratch;
  Array<Rect>& next_hl = c->hl_scratch;
  Array<Rect>& tmp = c->sel_rects;
  auto rects_same = [](const Array<Rect>& a, const Array<Rect>& b) -> bool {
    if (a.len != b.len) return false;
    for (u32 i = 0; i < a.len; ++i) {
      if (fabsf(a[i].x0 - b[i].x0) >= 0.25f || fabsf(a[i].y0 - b[i].y0) >= 0.25f ||
          fabsf(a[i].x1 - b[i].x1) >= 0.25f || fabsf(a[i].y1 - b[i].y1) >= 0.25f)
        return false;
    }
    return true;
  };
  for (u32 s : c->code_slots) {
    if (c->preedit.active && c->ime_slot == s) continue;
    EditorBlockSlot& b = c->slots[s];
    ui::Element* owner = b.live ? b.element.get() : nullptr;
    const model::Node* block = b.shown.node.get();
    if (!owner || !block || !block->is_textblock() || block->type->code) continue;
    const Rect pad = editor_padding_box(owner);
    next_code.clear();
    next_hl.clear();
    ui::Element* scan = owner->first;
    auto next_text = [&]() -> ui::Element* {
      while (scan) {
        ui::Element* ch = scan;
        scan = scan->next;
        if (ch->tag == ui::Tag::Text) return ch;
      }
      return nullptr;
    };
    ui::Element* kid = next_text();
    u32 seg_byte = 0;
    bool in_code = false;
    u32 code_from = 0;
    bool in_hl = false;
    u32 hl_from = 0;
    auto flush_pill = [&](Array<Rect>& dst, ui::Element* el, u32 from, u32 to, f32 hpad, f32 vtrim_max, f32 vtrim_frac) {
      if (!el || from >= to) return;
      const text::TextLayout* t = doc->runtime->text_of(el);
      if (!t) return;
      tmp.clear();
      text::text_selection_rects(t, from, to, &tmp);
      for (const Rect& r : tmp) {
        const f32 rx0 = clamp(el->rect.x0 + r.x0 - hpad, pad.x0, pad.x1);
        const f32 rx1 = clamp(el->rect.x0 + r.x1 + hpad, rx0, pad.x1);
        const f32 h = r.y1 - r.y0;
        const f32 trim = min(vtrim_max, h * vtrim_frac);
        const f32 ry0 = clamp(el->rect.y0 + r.y0 + trim, pad.y0, pad.y1);
        const f32 ry1 = clamp(el->rect.y0 + r.y1 - trim, ry0, pad.y1);
        if (rx1 > rx0 && ry1 > ry0) dst.push({rx0 - pad.x0, ry0 - pad.y0, rx1 - pad.x0, ry1 - pad.y0});
      }
      tmp.clear();
    };
    block->for_each([&](const model::Node* child, i32, i32) {
      if (editor_texty(child)) {
        const u32 len = child->is_text() ? (u32)child->text().len() : 1u;
        const bool code = child->is_text() && editor_has_code_mark(child->marks);
        const bool hl = child->is_text() && editor_has_mark_named(child->marks, "highlight");
        if (code && !in_code) {
          in_code = true;
          code_from = seg_byte;
        } else if (!code && in_code) {
          flush_pill(next_code, kid, code_from, seg_byte, 2.0f, 2.0f, 0.08f);
          in_code = false;
        }
        if (hl && !in_hl) {
          in_hl = true;
          hl_from = seg_byte;
        } else if (!hl && in_hl) {
          flush_pill(next_hl, kid, hl_from, seg_byte, 1.5f, 1.5f, 0.06f);
          in_hl = false;
        }
        seg_byte += len;
        return;
      }
      if (in_code) {
        flush_pill(next_code, kid, code_from, seg_byte, 2.0f, 2.0f, 0.08f);
        in_code = false;
      }
      if (in_hl) {
        flush_pill(next_hl, kid, hl_from, seg_byte, 1.5f, 1.5f, 0.06f);
        in_hl = false;
      }
      seg_byte = 0;
      kid = next_text();
    });
    if (in_code) flush_pill(next_code, kid, code_from, seg_byte, 2.0f, 2.0f, 0.08f);
    if (in_hl) flush_pill(next_hl, kid, hl_from, seg_byte, 1.5f, 1.5f, 0.06f);
    if (!rects_same(next_code, b.code_rects) || !rects_same(next_hl, b.hl_rects)) {
      b.code_rects.clear();
      for (const Rect& r : next_code) b.code_rects.push(r);
      b.hl_rects.clear();
      for (const Rect& r : next_hl) b.hl_rects.push(r);
      editor_redraw(c, b, frame);
    }
  }
}

inline void editor_place(EditorCore* c) {
  if (!c->view.state) return;
  {
    EditorViewScope scope(c);
    editor_place_marks(c);
    editor_place_code_pills(c);
    if (c->deco_waiting.len) editor_deco_resolve(c);
  }
  // The layout now shows what the placer's render saw; input waiting for it goes on.
  c->laid_doc_changes = c->seen_doc_changes;
  c->laid_preedit = c->seen_preedit;
  editor_motion_placed(c);
  if (c->on_placed) {
    Fn<void()> fn = c->on_placed;
    fn();
  }
}

// Mounted after the view's list. Every state change and every owner mount ticks it; it places the
// marks once per tick (and when the caret width changes), after layout, and renders nothing.
inline ui::Node* editor_placer(ui::Ui& ui, const EditorPlacerProps& p) {
  const ui::StateHandle<u32> tick = ui.use_state<u32>(0);
  const ui::Ref<EditorCore> core = p.core;
  ui.use_layout_effect([core, tick] {
    return [core, tick] {
      EditorCore* c = core.ptr();
      if (c && editor_same(c->placer, tick)) c->placer = {};
    };
  });
  ui.use_layout_effect(
      [core] {
        if (EditorCore* c = core.ptr()) editor_place(c);
      },
      tick.get(), p.caret_width);
  if (EditorCore* c = core.ptr()) {
    c->placer = tick;
    c->seen_doc_changes = c->doc_changes;
    c->seen_preedit = c->preedit.serial;
  }
  return ui.fragment();
}

}  // namespace iw::editor::detail

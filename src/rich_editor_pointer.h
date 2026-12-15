#pragma once
// Presses and drags in an editor's view, and the position at a point (EditorHandle::pos_at_point).
//
// The point. A press goes down the layout: the row at its height (the list's offsets), then in a
// container the child whose box starts above it (a binary search over the children's tops; in the
// gap between two, the nearer), down to a textblock or a block atom. In a textblock it takes the
// visual line nearest the point and the stop nearest its x on that line (editor_stop_near), so a
// press right of a line or in a list's indentation lands at the line's end or start, and one below
// the last row on the last line. Without chips, a binary search over the lines' tops finds that
// line and only it is read (EditorStats::line_scans 1 in a 2,000-line code block). A point above
// or below the view counts at its edge.
// EditorStats::hit_visits counts the boxes looked at: 13 for a press in a list of 2,000 items (the
// row, 11 items and the item's paragraph).
//
// Units. A press selects a stop, a double click a word (or a chip), a triple click the textblock; a
// press on a chip or a block atom selects it as a node. Shift extends the selection from its anchor
// (a node selection's node) by the press's unit. A drag extends from the range the press selected
// to the unit under the pointer, covering both: back over the pressed word, the word stays
// selected. A range ending at a block atom covers it ("Above", a rule, "Below": a drag from "Above"
// into "Below" selects the rule too).
//
// Drags. The root takes the pointer's capture, so moves outside the view come to it. While the
// pointer is above or below the view, an interval timer (16 ms) scrolls the list by half the
// distance past its edge, at least a px and at most two lines a step, and the selection follows
// after the next layout. A touch press puts the caret and does not drag.
//
// Stale layout. A press while an edit waits for its layout (or behind waiting input) waits in the
// input ring with its point in the list's content (EditorInput::press) and replays after the next
// layout, in order with the keys. A drag's move waits for the layout too; a change of the document
// during a drag ends it.
//
// Hooks. A press of any button goes to the plugins' pointer_down hooks first (editor_hooks.h), with
// the stop under it, the chip or leaf block there and the point in its box; a press a hook takes,
// or whose hooks changed the document, moves no caret and starts no drag.
#include "rich_editor_view.h"
#include "model/caret.h"
#include "model/selection.h"
#include "ui/events.h"

namespace iw::editor::detail {

// ---- The point

// The part of the view that shows rows (the list's scrollport, within the clips over it and the
// window) and how far p is past it vertically (negative above, positive below); p moves into it.
// False when the view shows no rows.
inline bool editor_clamp_point(EditorCore* c, V2* p, f32* over) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* scroller = c->layout.alive() ? c->layout.scroller() : nullptr;
  if (!doc || !scroller) return false;
  const ui::ElementBox b = ui::element_box(scroller, doc);
  const Rect r = intersect(intersect(b.padding, b.clip), Rect{0, 0, doc->viewport.x, doc->viewport.y});
  if (r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1) return false;
  *over = p->y < r.y0 ? p->y - r.y0 : p->y > r.y1 ? p->y - r.y1 : 0;
  p->x = clamp(p->x, r.x0 + 0.5f, r.x1 - 0.5f);
  p->y = clamp(p->y, r.y0 + 0.5f, r.y1 - 0.5f);
  return true;
}

// Window y as an offset in the list's content (row_offset's), from the first rendered row.
inline bool editor_content_y(EditorCore* c, f32 wy, f64* y) {
  const ui::VirtualListHandle& l = c->layout;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  const ui::IndexRange rows = l.alive() ? l.rendered() : ui::IndexRange{};
  ui::Element* row = doc && !rows.empty() ? l.row_element(rows.start) : nullptr;
  if (!row) return false;
  *y = l.row_offset(rows.start) + (f64)(wy - ui::element_box(row, doc).border.y0);
  return true;
}

// The element showing child i of the container slot b shows, and its slot: null when its owner is
// not mounted.
inline ui::Element* editor_child_element(EditorCore* c, const EditorBlockSlot& b, u32 i, u32* slot) {
  ++c->stats.hit_visits;
  const u32* s = c->slot_of_key.find(b.shown.keys[i]);
  if (!s || !c->slots[*s].live) return nullptr;
  *slot = *s;
  return c->slots[*s].element.get();
}

// Element e's border rect in ancestor's border-box coordinates. Zero loop iterations for direct
// children; handles containers that wrap children inside a layout flex column (callout, toggle, list).
inline Rect editor_rect_in(const ui::Element* e, const ui::Element* ancestor) {
  Rect r = e->rect;
  for (const ui::Element* p = e->parent; p && p != ancestor; p = p->parent) {
    r.x0 += p->rect.x0;
    r.y0 += p->rect.y0;
    r.x1 += p->rect.x0;
    r.y1 += p->rect.y0;
  }
  return r;
}

// What a press at window point p hits in row `index`: down the nested blocks at its height to a
// textblock or a leaf block. False when an owner on the way does not show the document yet.
inline bool editor_hit_row(EditorCore* c, u32 index, V2 p, EditorHit* out) {
  ++c->stats.hit_visits;
  ui::Document* doc = c->ui->document();
  const model::Node* d = c->view.state->doc.get();
  if (index >= (u32)d->child_count()) return false;
  const u32* found = c->slot_of_key.find(c->keys[index]);
  if (!found || !c->slots[*found].live) return false;
  u32 slot = *found;
  const model::Node* node = d->child((i32)index);
  ui::Element* el = c->slots[slot].element.get();
  if (!el || c->slots[slot].shown.node.get() != node) return false;
  const Rect box = ui::element_box(el, doc).border;
  // The point in the current block's box (child rects are in their parent's).
  f32 x = p.x - box.x0, y = p.y - box.y0, h = box.y1 - box.y0;
  i32 before = d->content().offset_at((i32)index);  // the position before node
  while (!node->is_textblock() && !node->is_leaf()) {
    const EditorBlockSlot& b = c->slots[slot];
    const u32 total = (u32)node->child_count();
    if (!total || b.shown.keys.len != total) return false;
    if (node->type->name == "table") {
      // 2D cell hit-test: scan all mounted cells across rows so colspan/rowspan and horizontal
      // overflow scroll resolve to the exact visible cell under (p.x, p.y).
      bool found_cell = false;
      bool best_vis = false;
      f32 best_dy = 1e30f;
      f32 best_dx = 1e30f;
      u32 best_cell_slot = kEditorNoSlot;
      const model::Node* best_cell = nullptr;
      ui::Element* best_cell_el = nullptr;
      Rect best_cell_box{};
      i32 best_cell_before = 0;
      for (u32 ri = 0; ri < total; ++ri) {
        u32 row_slot = 0;
        ui::Element* row_el = editor_child_element(c, b, ri, &row_slot);
        if (!row_el) continue;
        const model::Node* row = node->child((i32)ri);
        const EditorBlockSlot& rb = c->slots[row_slot];
        if (rb.shown.node.get() != row) continue;
        const u32 cn = (u32)row->child_count();
        if (rb.shown.keys.len != cn) continue;
        const i32 row_before = before + 1 + node->content().offset_at((i32)ri);
        for (u32 ci = 0; ci < cn; ++ci) {
          u32 cell_slot = 0;
          ui::Element* cell_el = editor_child_element(c, rb, ci, &cell_slot);
          if (!cell_el) continue;
          const model::Node* cell = row->child((i32)ci);
          if (c->slots[cell_slot].shown.node.get() != cell) continue;
          const ui::ElementBox eb = ui::element_box(cell_el, doc);
          const Rect cb = eb.border;
          const f32 vx0 = max(cb.x0, eb.clip.x0);
          const f32 vx1 = min(cb.x1, eb.clip.x1);
          const bool vis = vx1 > vx0 + 0.5f;
          const f32 hx0 = vis ? vx0 : cb.x0;
          const f32 hx1 = vis ? vx1 : cb.x1;
          const f32 dy = p.y < cb.y0 ? cb.y0 - p.y : p.y > cb.y1 ? p.y - cb.y1 : 0.0f;
          const f32 dx = p.x < hx0 ? hx0 - p.x : p.x > hx1 ? p.x - hx1 : 0.0f;
          const bool better = !found_cell || (vis && !best_vis) ||
                              (vis == best_vis && (dy < best_dy - 0.5f || (fabsf(dy - best_dy) <= 0.5f && dx < best_dx)));
          if (better) {
            found_cell = true;
            best_vis = vis;
            best_dy = dy;
            best_dx = dx;
            best_cell_slot = cell_slot;
            best_cell = cell;
            best_cell_el = cell_el;
            best_cell_box = cb;
            best_cell_before = row_before + 1 + row->content().offset_at((i32)ci);
          }
        }
      }
      if (!found_cell) return false;
      before = best_cell_before;
      x = p.x - best_cell_box.x0;
      y = p.y - best_cell_box.y0;
      h = best_cell_box.y1 - best_cell_box.y0;
      node = best_cell;
      slot = best_cell_slot;
      el = best_cell_el;
      continue;
    }
    const bool closed_toggle = node->type->name == "toggle" && !node->attr("open").truthy();
    const u32 n = closed_toggle ? 1u : total;
    // A binary search over the children's tops: above, the last child whose box starts above the
    // point; below, the one after it.
    u32 lo = 0, hi = n, i = 0, s = 0, above_slot = 0, below_slot = 0;
    ui::Element *above = nullptr, *below = nullptr;
    Rect above_r{}, below_r{};
    while (lo < hi) {
      const u32 mid = (lo + hi) / 2;
      ui::Element* e = editor_child_element(c, b, mid, &s);
      if (!e) return false;
      const Rect r = editor_rect_in(e, el);
      if (r.y0 > y) {
        hi = mid;
        below = e;
        below_slot = s;
        below_r = r;
      } else {
        lo = mid + 1;
        above = e;
        above_slot = s;
        above_r = r;
        i = mid;
      }
    }
    // Above the first child: the first; in the gap between two: the nearer.
    ui::Element* e = above;
    u32 child_slot = above_slot;
    Rect er = above_r;
    if (!above || (below && y > above_r.y1 && below_r.y0 - y < y - above_r.y1)) {
      e = below;
      child_slot = below_slot;
      er = below_r;
      i = lo;
    }
    const model::Node* child = node->child((i32)i);
    if (c->slots[child_slot].shown.node.get() != child) return false;
    before += 1 + node->content().offset_at((i32)i);
    x -= er.x0;
    y -= er.y0;
    h = er.y1 - er.y0;
    node = child;
    slot = child_slot;
    el = e;
  }
  *out = {};
  out->block = before;
  out->local = {x, y};
  if (node->is_leaf()) {
    const i32 after = before + node->node_size();
    out->pos = y < h * 0.5f ? before : after;
    out->under = before;
    if (model::node_selectable(node)) {
      out->node = before;
      out->node_end = after;
    }
    return true;
  }
  const i32 start = before + 1;
  if (ui::Element* text_el = editor_text_owner(c->slots[slot]); text_el && text_el != el) {
    const Rect tbox = ui::element_box(text_el, doc).border;
    x = p.x - tbox.x0;
    y = p.y - tbox.y0;
    if (node->type->code && text_el->parent) {
      const ui::Attr* slot_attr = ui::find_attr(text_el->parent, "data-slot");
      if (slot_attr && slot_attr->value == Str("code-block-scroll")) {
        const Rect sbox = ui::element_box(text_el->parent, doc).padding;
        if (p.x < sbox.x0) {
          x = 0.0f;
        } else if (p.x > sbox.x1) {
          x = max(0.0f, sbox.x1 - tbox.x0);
        }
      }
    }
    out->local = {x, y};
  }
  const EditorLineWant at_y[] = {{.by_y = true, .y = y}};
  if (!editor_line_items(c, slot, start, {at_y, 1})) return false;
  u32 line = 0;
  f32 best = 1e30f;
  for (const EditorLineItem& it : c->items) {
    const f32 dy = y < it.y0 ? it.y0 - y : y > it.y1 ? y - it.y1 : 0;
    if (dy < best) {
      best = dy;
      line = it.group;
    }
  }
  bool upstream = false;
  const i32 target = editor_stop_near(c, line, x, &upstream);
  if (target < 0) return false;
  const model::ResolvedPos head = model::snap_caret(model::resolve(d, target), -1);
  out->pos = head.pos;
  out->upstream = upstream && head.pos == target;
  out->text = true;
  for (const EditorLineItem& it : c->items) {
    if (!it.chip || x < it.x0 || x > it.x1 || y < it.y0 || y > it.y1) continue;
    out->under = it.from;
    out->local = {x - it.x0, y - it.y0};
    const model::Node* chip = node->node_at(it.from - start);
    if (chip && model::node_selectable(chip)) {
      out->node = it.from;
      out->node_end = it.to;
    }
    break;
  }
  return true;
}

// What a press at (x, y) hits: x in the view's box, y in the list's content (above the first row:
// the first row; below the last: the last). False when the row there is not rendered or its owners
// do not show the document yet.
inline bool editor_hit_content(EditorCore* c, f64 y, f32 x, EditorHit* out) {
  const ui::VirtualListHandle& l = c->layout;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  if (!doc || !root || !l.alive() || !c->view.state || !c->keys.len) return false;
  const u32 index = min(l.index_at(max(0.0, y)), c->keys.len - 1);
  ui::Element* row = l.row_element(index);
  if (!row) return false;
  const V2 p = {ui::element_box(root, doc).border.x0 + x, ui::element_box(row, doc).border.y0 + (f32)(y - l.row_offset(index))};
  return editor_hit_row(c, index, p, out);
}

// What a press at window point p (in the view's rows) hits.
inline bool editor_hit(EditorCore* c, V2 p, EditorHit* out) {
  ui::Element* root = c->root.get();
  f64 y = 0;
  if (!root || !editor_content_y(c, p.y, &y)) return false;
  return editor_hit_content(c, y, p.x - ui::element_box(root, c->ui->document()).border.x0, out);
}

// ---- Selections

// pos when it is in inline content, else the nearest text position towards dir (the other way when
// there is none): a range's end there covers a block atom next to it.
inline model::ResolvedPos editor_text_edge(const model::Node* d, i32 pos, i32 dir) {
  const model::ResolvedPos rp = model::resolve(d, pos);
  if (rp.parent()->inline_content()) return rp;
  model::Selection s = model::find_selection_from(rp, dir, true);
  if (!s) s = model::find_selection_from(rp, -dir, true);
  return s ? s.head_pos() : rp;
}

// The range a press's unit covers at hit, [a, b]: a node under the point (a double click's, or any
// press's on a block atom), the word or the textblock, or the stop.
inline void editor_unit_range(const model::Node* d, const EditorHit& hit, u8 unit, i32* a, i32* b) {
  if (hit.node >= 0 && (unit == 1 || !hit.text)) {
    *a = hit.node;
    *b = hit.node_end;
    return;
  }
  if (!hit.text || unit == 0) {
    *a = *b = hit.pos;
    return;
  }
  const model::ResolvedPos rp = model::resolve(d, hit.pos);
  if (unit == 1) {
    model::word_range_at(rp, a, b);
  } else {
    *a = rp.start();
    *b = rp.end();
  }
}

// A drag's or a Shift press's selection: the range [from, to] the press selected (node: its node,
// or -1) and the unit at hit, covered both; the node again when the pointer is back on it.
inline model::Selection editor_extend(const model::Node* d, const EditorHit& hit, u8 unit, i32 from, i32 to, i32 node) {
  if (node >= 0 && hit.node == node) return model::node_selection(d, node);
  i32 a = 0, b = 0;
  editor_unit_range(d, hit, unit, &a, &b);
  if (a < from) return model::text_between(editor_text_edge(d, to, 1), editor_text_edge(d, a, -1));
  return model::text_between(editor_text_edge(d, from, -1), editor_text_edge(d, max(b, to), 1));
}

// The selection a press with `unit` makes at hit, and the range it selects ([from, to]; node: the
// selected node, or -1).
inline model::Selection editor_press_selection(const model::Node* d, const EditorHit& hit, u8 unit, i32* from, i32* to,
                                               i32* node) {
  *node = -1;
  if (hit.node >= 0 && (unit == 0 || !hit.text)) {
    *from = *node = hit.node;
    *to = hit.node_end;
    return model::node_selection(d, hit.node);
  }
  if (!hit.text) {
    const model::Selection s = model::selection_near(model::resolve(d, hit.pos), hit.pos > hit.block ? 1 : -1);
    if (s) {
      *from = s.from();
      *to = s.to();
      if (s.is_node()) *node = *from;
    }
    return s;
  }
  i32 a = 0, b = 0;
  editor_unit_range(d, hit, unit, &a, &b);
  *from = a;
  *to = b;
  if (a == b) return model::text_selection(model::resolve(d, a));
  return model::text_between(model::resolve(d, a), model::resolve(d, b));
}

// Puts a press's or a drag's selection: a transaction when it changed (the head keeps the affinity
// the point gave it), else the caret's affinity, shown and blinking from now.
inline void editor_select(EditorCore* c, const model::Selection& next, const EditorHit& hit, u64 time_ns) {
  if (!next) return;
  const bool upstream = hit.upstream && next.head() == hit.pos;
  const model::StateRef keep = c->view.state;
  if (next.eq(keep->selection)) {
    if (next.cursor() && upstream != c->head_upstream) {
      c->head_upstream = upstream;
      editor_tick(c->placer);
    }
    editor_blink_restart(c);
    editor_caret_show(c);
    return;
  }
  c->pred_set = true;
  c->pred_pos = next.head();
  c->pred_upstream = upstream;
  c->goal_next_set = false;
  EditorEventScope time(c, time_ns);
  EditorModelScope scope(c);
  model::Transaction tr = keep->tr();
  tr.set_selection(next);
  tr.set_meta_ptr(&model::kMetaUiEvent, "pointer");
  editor_dispatch(c, tr, c->site);
}

// Offers a press at hit to the plugins' pointer_down hooks in priority order (editor_hooks.h): true
// when one took it. Its transactions carry the press's time; once one changed the document, the
// later hooks do not get the press.
inline bool editor_press_hooks(EditorCore* c, const EditorHit& hit, u8 clicks, platform::MouseButton button, u8 mods,
                               u64 time_ns) {
  const model::StateRef keep = c->view.state;  // the press's nodes, through the hooks' dispatches
  const EditorPress press{.pos = hit.pos,
                          .node_pos = hit.under,
                          .node = keep->doc->node_at(hit.under >= 0 ? hit.under : hit.block),
                          .local = hit.local,
                          .clicks = clicks,
                          .button = button,
                          .mods = mods};
  const u64 doc_changes = c->doc_changes;
  EditorEventScope time(c, time_ns);
  EditorModelScope scope(c);
  for (u32 i = 0; i < c->pointers.len && c->doc_changes == doc_changes; ++i)
    if (c->pointers[i]->pointer_down(&c->view, press)) return true;
  return false;
}

// A press at hit, live or replayed: the plugins' pointer_down hooks first, then a primary press's
// selection; the latest press sets the range its drag keeps. A press a hook took, or whose hooks
// changed the document (its positions are stale), selects nothing and ends its drag.
inline void editor_press_at(EditorCore* c, const EditorHit& hit, u8 clicks, platform::MouseButton button, u8 mods, u64 time_ns,
                            u32 serial) {
  const u64 doc_changes = c->doc_changes;
  const bool taken = c->pointers.len && editor_press_hooks(c, hit, clicks, button, mods, time_ns);
  if (button == platform::MouseButton::Right) {
    if (taken || c->doc_changes != doc_changes) return;
    const model::EditorState* st = c->view.state.get();
    const model::Node* d = st->doc.get();
    const model::Selection& main = st->selection.main();
    bool inside = false;
    if (!main.empty()) {
      if (model::is_cell_selection(main)) {
        model::ResolvedPos hc;
        if (hit.pos >= 0 && hit.pos <= d->content_size() && model::cell_around(model::resolve(d, hit.pos), &hc) &&
            model::in_same_table(main.anchor_pos(), hc)) {
          const model::Node* tbl = main.anchor_pos().node(main.anchor_pos().depth - 1);
          const i32 tbl_start = main.anchor_pos().start(main.anchor_pos().depth - 1);
          const model::TableMapRef map = model::table_map(tbl);
          model::TableRect ra{}, rh{}, rc{};
          if (map && map->find_cell(main.anchor_pos().pos - tbl_start, &ra) &&
              map->find_cell(main.head_pos().pos - tbl_start, &rh) &&
              map->find_cell(hc.pos - tbl_start, &rc)) {
            const i32 left = min(ra.left, rh.left);
            const i32 right = max(ra.right, rh.right);
            const i32 top = min(ra.top, rh.top);
            const i32 bottom = max(ra.bottom, rh.bottom);
            inside = rc.left >= left && rc.right <= right && rc.top >= top && rc.bottom <= bottom;
          }
        }
      } else if (main.is_node()) {
        inside = hit.under >= 0 && hit.under == main.from();
      } else {
        inside = hit.pos >= main.from() && hit.pos <= main.to();
      }
    }
    if (!inside) {
      i32 from = -1, to = -1, node = -1;
      const model::Selection next = editor_press_selection(d, hit, 0, &from, &to, &node);
      c->goal_set = false;
      editor_select(c, next, hit, time_ns);
    }
    return;
  }
  if (button != platform::MouseButton::Left) return;
  if (taken || c->doc_changes != doc_changes) {
    if (serial == c->drag.serial) editor_drag_end(c);
    return;
  }
  const model::Node* d = c->view.state->doc.get();
  const u8 unit = clicks >= 3 ? 2 : clicks == 2 ? 1 : 0;
  i32 from = -1, to = -1, node = -1;
  model::Selection next;
  if (mods & platform::ModShift) {
    const model::Selection& main = c->view.state->selection.main();
    if (model::is_cell_selection(main)) {
      model::ResolvedPos hit_cell;
      const model::ResolvedPos anchor_cell = main.anchor_pos();
      const model::Selection inner = model::selection_near(model::resolve(d, anchor_cell.pos + 1), 1);
      from = to = inner.from();
      if (model::cell_around(model::resolve(d, hit.pos), &hit_cell) && model::in_same_table(anchor_cell, hit_cell)) {
        next = model::cell_selection(anchor_cell, hit_cell);
      } else {
        next = editor_extend(d, hit, unit, from, to, node);
      }
    } else if (main.is_node()) {
      from = node = main.from();
      to = main.to();
      next = editor_extend(d, hit, unit, from, to, node);
    } else {
      from = to = main.anchor();
      next = editor_extend(d, hit, unit, from, to, node);
    }
  } else {
    next = editor_press_selection(d, hit, unit, &from, &to, &node);
  }
  EditorDrag& g = c->drag;
  if (serial == g.serial) {
    g.unit = unit;
    g.from = from;
    g.to = to;
    g.node = node;
    g.doc_changes = c->doc_changes;
  }
  c->goal_set = false;  // a press that keeps the selection drops the goal x too
  editor_select(c, next, hit, time_ns);
}

inline void editor_press_replay(EditorCore* c, const EditorInput& in) {
  EditorHit hit;
  bool found = false;
  {
    EditorViewScope scope(c);
    found = editor_hit_content(c, in.y, in.x, &hit);
  }
  if (found) editor_press_at(c, hit, in.clicks, in.button, in.mods, in.time, in.serial);
  else if (in.button == platform::MouseButton::Left && in.serial == c->drag.serial) editor_drag_end(c);
}

// ---- Drags

inline void editor_autoscroll_stop(EditorCore* c) {
  if (c->drag.armed && c->ui) c->ui->clear_timer(c->drag.timer);
  c->drag.armed = false;
  c->drag.timer = {};
}

// The drag stops following the pointer. A move waiting for the layout still lands (the release's).
inline void editor_drag_end(EditorCore* c) {
  const bool was = c->drag.active;
  c->drag.active = false;
  editor_autoscroll_stop(c);
  if (was) editor_notify_interaction(c);
}

// The drag's range is set and the layout shows the state: a move can extend the selection.
inline bool editor_drag_ready(const EditorCore* c) {
  return c->drag.from >= 0 && !c->page.active && c->ring_next >= c->ring.len && editor_laid(c);
}

// Extends the selection from the press's range to the unit under the pointer. False when the
// layout cannot say yet; a change of the document since the press ends the drag.
inline bool editor_drag_extend(EditorCore* c) {
  EditorDrag& g = c->drag;
  if (!c->view.state) return true;
  if (g.doc_changes != c->doc_changes) {
    editor_drag_end(c);
    g.pending = false;
    return true;
  }
  V2 p = g.pos;
  f32 over = 0;
  EditorHit hit;
  bool found = false;
  {
    EditorViewScope scope(c);
    found = editor_clamp_point(c, &p, &over) && editor_hit(c, p, &hit);
  }
  if (!found) return false;
  editor_select(c, editor_extend(c->view.state->doc.get(), hit, g.unit, g.from, g.to, g.node), hit, g.time);
  return true;
}

// A step of the autoscroll: half the distance past the view's edge, at least a px and at most two
// lines (the head's, else 24 px). It stops when the pointer is back over the rows, the drag ended
// or the list scrolls no further.
inline void editor_autoscroll_tick(EditorCore* c) {
  EditorDrag& g = c->drag;
  const ui::VirtualListHandle& l = c->layout;
  V2 p = g.pos;
  f32 over = 0;
  if (!g.active || !c->ui || !l.alive() || !editor_clamp_point(c, &p, &over) || over == 0) {
    editor_autoscroll_stop(c);
    return;
  }
  const f32 line = c->head_slot != kEditorNoSlot && c->head_mark.y1 > c->head_mark.y0 ? c->head_mark.y1 - c->head_mark.y0 : 24;
  const f32 step = min(max(fabsf(over) * 0.5f, 1.0f), 2 * line);
  const f64 offset = l.scroll_offset();
  l.scroll_by(over < 0 ? -step : step);
  if (l.scroll_offset() == offset) {
    editor_autoscroll_stop(c);
    return;
  }
  g.pending = true;
  g.retries = 0;
  g.time = c->ui->now();
  editor_tick(c->placer);
}

// Starts the autoscroll while the dragging pointer is above or below the rows.
inline void editor_autoscroll(EditorCore* c) {
  EditorDrag& g = c->drag;
  V2 p = g.pos;
  f32 over = 0;
  if (!g.active || g.armed || !c->ui || !editor_clamp_point(c, &p, &over) || over == 0) return;
  const ui::Ref<EditorCore> self = c->self;
  g.timer = c->ui->set_interval(
      [self] {
        if (EditorCore* core = self.ptr()) editor_autoscroll_tick(core);
      },
      16);
  g.armed = true;
}

// A press in the view (its PointerDown, bubbling to the root): for a primary press the
// composition's commit first, then the plugins' pointer_down hooks, then for a primary press the
// selection at the point and a drag following the pointer (not a touch's). A press of another
// button reaches only the hooks.
inline void editor_press(EditorCore* c, ui::Event& e) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  const bool primary = e.button == platform::MouseButton::Left;
  const bool secondary = e.button == platform::MouseButton::Right;
  if (!doc || !root || !c->view.state || e.prevented || (!primary && !secondary && !c->pointers.len)) return;
  if (e.target && e.target->text_field() != nullptr) return;
  EditorDrag& g = c->drag;
  u32 serial = 0;
  if (primary) {
    c->ime.commit();  // the composition goes in before the press moves the caret
    editor_drag_end(c);
    const bool touch = e.pointer.type == platform::PointerType::Touch;
    if (!touch) ui::set_pointer_capture(doc, root, e.pointer.id);
    g.active = !touch;
    g.pending = false;
    serial = ++g.serial;
    g.pointer = e.pointer.id;
    g.from = g.to = g.node = -1;
    g.time = e.time;
    g.pos = e.pos;
    if (g.active) editor_notify_interaction(c);
  } else if (secondary) {
    c->ime.commit();
  }
  V2 p = e.pos;
  f32 over = 0;
  EditorHit hit;
  bool found = false;
  {
    EditorViewScope scope(c);
    if (!editor_clamp_point(c, &p, &over)) {
      found = false;
    } else if (editor_can_wait(c) && (c->ring_next < c->ring.len || c->page.active || !editor_laid(c))) {
      f64 y = 0;
      if (editor_content_y(c, p.y, &y)) {
        c->ring.push({.time = e.time,
                      .mods = e.mods,
                      .press = true,
                      .clicks = e.clicks,
                      .button = e.button,
                      .serial = serial,
                      .x = p.x - ui::element_box(root, doc).border.x0,
                      .y = y});
        return;
      }
    } else {
      found = editor_hit(c, p, &hit);
    }
  }
  if (found) editor_press_at(c, hit, e.clicks, e.button, e.mods, e.time, serial);
  else if (primary) editor_drag_end(c);
}

// A move of the dragging pointer: the selection follows it (after the layout when it is stale), and
// the list scrolls while it is above or below the rows.
inline void editor_drag_move(EditorCore* c, ui::Event& e) {
  EditorDrag& g = c->drag;
  if (!g.active || e.pointer.id != g.pointer) return;
  g.pos = e.pos;
  g.time = e.time;
  if (!editor_drag_ready(c) || !editor_drag_extend(c)) {
    g.pending = true;
    g.retries = 0;
    editor_tick(c->placer);
  }
  editor_autoscroll(c);
}

// After the placer ran: a move or a scroll waiting for the layout extends the selection (after the
// release too), with up to three more placer runs while the rows there render.
inline void editor_drag_placed(EditorCore* c) {
  EditorDrag& g = c->drag;
  if (!g.pending || c->page.active || c->ring_next < c->ring.len || !editor_laid(c)) return;
  g.pending = false;
  if (g.from >= 0 && !editor_drag_extend(c) && g.retries++ < 3) {
    g.pending = true;
    editor_tick(c->placer);
  }
}

// ---- The position at a point

// EditorHandle::pos_at_point: p in the view's box.
inline i32 editor_pos_at_point(EditorCore* c, V2 p) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  if (!doc || !root || !c->view.state || !editor_laid(c)) return -1;
  const Rect box = ui::element_box(root, doc).border;
  V2 w = {box.x0 + p.x, box.y0 + p.y};
  if (w.x < box.x0 || w.x >= box.x1 || w.y < box.y0 || w.y >= box.y1) return -1;
  f32 over = 0;
  EditorHit hit;
  {
    EditorViewScope scope(c);
    if (!editor_clamp_point(c, &w, &over) || !editor_hit(c, w, &hit)) return -1;
  }
  i32 from = 0, to = 0, node = -1;
  const model::Selection s = editor_press_selection(c->view.state->doc.get(), hit, 0, &from, &to, &node);
  if (!s) return -1;
  return s.is_node() ? s.from() : s.head();
}

// ---- Link and page-link hover & hit-testing

inline bool editor_hover_same(const EditorHover& a, EditorHoverKind kind, i32 from, i32 to, Str value) {
  return a.kind == kind && a.from == from && a.to == to && a.value.str() == value;
}

inline void editor_hover_set_target(EditorCore* c, u32 target_slot, u32 link_slot, i32 link_from, i32 link_to,
                                    EditorHoverKind kind, i32 doc_from, i32 doc_to, Rect view_rect, Str value) {
  const bool underline_changed =
      c->hover_link_slot != link_slot || c->hover_link_from != link_from || c->hover_link_to != link_to;
  if (underline_changed) {
    const u32 old_slot = c->hover_link_slot;
    c->hover_link_slot = link_slot;
    c->hover_link_from = link_from;
    c->hover_link_to = link_to;
    if (old_slot != kEditorNoSlot && old_slot < c->slots.len && c->slots[old_slot].live)
      editor_tick(c->slots[old_slot].tick);
    if (link_slot != kEditorNoSlot && link_slot != old_slot && link_slot < c->slots.len && c->slots[link_slot].live)
      editor_tick(c->slots[link_slot].tick);
  }
  const bool target_changed = !editor_hover_same(c->hover, kind, doc_from, doc_to, value);
  c->hover_slot = target_slot;
  c->hover.kind = kind;
  c->hover.from = doc_from;
  c->hover.to = doc_to;
  c->hover.rect = view_rect;
  if (target_changed) {
    c->hover.value.clear();
    c->hover.value.append(value);
    if (c->on_hover_change) c->on_hover_change();
  }
}

inline void editor_hover_clear(EditorCore* c) {
  editor_hover_set_target(c, kEditorNoSlot, kEditorNoSlot, -1, -1, EditorHoverKind::None, -1, -1, {}, Str());
}

// Finds the link mark span inside block whose rendered glyph rects contain local (in owner's box).
inline bool editor_find_link_at(EditorCore* c, const ui::Document* doc, ui::Element* owner, const model::Node* block,
                                V2 local, i32* out_off_from, i32* out_off_to, Str* out_href, Rect* out_rect) {
  if (!doc || !doc->runtime || !owner || !block || !block->is_textblock() || block->type->code) return false;
  bool any_link = false;
  block->for_each([&](const model::Node* child, i32, i32) {
    if (!any_link && child->is_text() && editor_has_mark_named(child->marks, "link")) any_link = true;
  });
  if (!any_link) return false;
  const f32 lx = local.x, ly = local.y;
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
  bool in_link = false;
  u32 link_seg_from = 0;
  i32 link_off_from = -1, link_off_to = -1;
  bool hit_any = false;
  i32 hit_from = -1, hit_to = -1;
  Str hit_href;
  Rect hit_rect{};
  Array<Rect>& tmp = c->sel_rects;
  auto test_link = [&](ui::Element* el, u32 sfrom, u32 sto, i32 ofrom, i32 oto, Str href) {
    if (hit_any || !el || sfrom >= sto) return;
    const text::TextLayout* t = doc->runtime->text_of(el);
    if (!t) return;
    tmp.clear();
    text::text_selection_rects(t, sfrom, sto, &tmp);
    for (const Rect& r : tmp) {
      const f32 rx0 = el->rect.x0 + r.x0, ry0 = el->rect.y0 + r.y0;
      const f32 rx1 = el->rect.x0 + r.x1, ry1 = el->rect.y0 + r.y1;
      if (lx >= rx0 && lx <= rx1 && ly >= ry0 && ly <= ry1) {
        hit_any = true;
        hit_from = ofrom;
        hit_to = oto;
        hit_href = href;
        hit_rect = {rx0, ry0, rx1, ry1};
        break;
      }
    }
    tmp.clear();
  };
  auto link_mark = [](const model::MarkSet* marks) -> const model::Mark* {
    if (!marks) return nullptr;
    for (u32 i = 0; i < marks->count; ++i)
      if ((*marks)[i]->type->name == Str("link")) return (*marks)[i];
    return nullptr;
  };
  Str link_href;
  block->for_each([&](const model::Node* child, i32 offset, i32) {
    if (editor_texty(child)) {
      const u32 len = child->is_text() ? (u32)child->text().len() : 1u;
      const model::Mark* lm = child->is_text() ? link_mark(child->marks) : nullptr;
      const Str href = lm ? lm->attr("href").str() : Str();
      if (in_link && (!lm || href != link_href)) {
        test_link(kid, link_seg_from, seg_byte, link_off_from, link_off_to, link_href);
        in_link = false;
      }
      if (lm && !in_link) {
        in_link = true;
        link_href = href;
        link_seg_from = seg_byte;
        link_off_from = offset;
      }
      if (lm) link_off_to = offset + child->node_size();
      seg_byte += len;
      return;
    }
    if (in_link) {
      test_link(kid, link_seg_from, seg_byte, link_off_from, link_off_to, link_href);
      in_link = false;
    }
    seg_byte = 0;
    kid = next_text();
  });
  if (in_link) test_link(kid, link_seg_from, seg_byte, link_off_from, link_off_to, link_href);
  if (!hit_any) return false;
  if (out_off_from) *out_off_from = hit_from;
  if (out_off_to) *out_off_to = hit_to;
  if (out_href) *out_href = hit_href;
  if (out_rect) *out_rect = hit_rect;
  return true;
}

inline bool editor_slot_composing(EditorCore* c, u32 slot) {
  if (!c->preedit.active || slot >= c->slots.len) return false;
  if (c->ime_slot == slot) return true;
  if (c->preedit.key != 0 && c->slots[slot].key == c->preedit.key) return true;
  i32 ps = 0;
  return c->ime_slot == kEditorNoSlot && editor_owner_at(c, c->preedit.from, &ps) == slot;
}

inline bool editor_link_at_local(EditorCore* c, i32 pos, V2 local, i32* out_from, i32* out_to, String* out_href) {
  const ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  if (!doc || !c->view.state || pos < 0 || pos > c->view.state->doc->content_size()) return false;
  i32 start = 0;
  const u32 slot = editor_owner_at(c, pos, &start);
  if (slot == kEditorNoSlot || !c->slots[slot].live || editor_slot_composing(c, slot)) return false;
  ui::Element* owner = editor_text_owner(c->slots[slot]);
  const model::Node* block = c->slots[slot].shown.node.get();
  i32 ofrom = -1, oto = -1;
  Str href;
  if (!editor_find_link_at(c, doc, owner, block, local, &ofrom, &oto, &href, nullptr)) return false;
  if (out_from) *out_from = start + ofrom;
  if (out_to) *out_to = start + oto;
  if (out_href) {
    out_href->clear();
    out_href->append(href);
  }
  return true;
}

// Finds the bounding box of the inline chip at offset target_off inside owner's box.
inline bool editor_chip_rect(ui::Element* owner, const model::Node* block, i32 target_off, Rect* out) {
  if (!owner || !block || !out) return false;
  u32 chip_idx = 0;
  bool found = false;
  block->for_each([&](const model::Node* child, i32 offset, i32) {
    if (found || editor_texty(child)) return;
    if (offset == target_off) {
      found = true;
      return;
    }
    ++chip_idx;
  });
  if (!found) return false;
  u32 seen = 0;
  for (ui::Element* ch = owner->first; ch; ch = ch->next) {
    if (ch->tag != ui::Tag::Span) continue;
    if (seen == chip_idx) {
      *out = ch->rect;
      return true;
    }
    ++seen;
  }
  return false;
}

// Tracks whether the pointer lies directly over a link-marked text span or a page-link chip.
inline void editor_hover_move(EditorCore* c, ui::Event& e) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  if (!doc || !doc->runtime || !root || !c->view.state || !editor_laid(c)) {
    editor_hover_clear(c);
    return;
  }
  const ui::VirtualListHandle& l = c->layout;
  if (!l.alive() || !c->keys.len) {
    editor_hover_clear(c);
    return;
  }
  const Rect box = ui::element_box(root, doc).border;
  if (e.pos.x < box.x0 || e.pos.x >= box.x1 || e.pos.y < box.y0 || e.pos.y >= box.y1) {
    editor_hover_clear(c);
    return;
  }
  f64 cy = 0;
  if (!editor_content_y(c, e.pos.y, &cy) || cy < 0.0) {
    editor_hover_clear(c);
    return;
  }
  const u32 index = min(l.index_at(cy), c->keys.len - 1);
  ui::Element* row = l.row_element(index);
  if (!row) {
    editor_hover_clear(c);
    return;
  }
  const Rect rbox = ui::element_box(row, doc).border;
  if (e.pos.y < rbox.y0 || e.pos.y > rbox.y1) {
    editor_hover_clear(c);
    return;
  }
  EditorHit hit;
  bool found = false;
  {
    EditorViewScope scope(c);
    found = editor_hit_row(c, index, e.pos, &hit);
  }
  if (!found) {
    editor_hover_clear(c);
    return;
  }
  if (hit.under >= 0 && hit.under < c->view.state->doc->content_size()) {
    const model::Node* node = c->view.state->doc->node_at(hit.under);
    if (node && node->type->name == "page_link") {
      i32 start = 0;
      const u32 slot = editor_owner_at(c, hit.under, &start);
      if (slot == kEditorNoSlot || !c->slots[slot].live || editor_slot_composing(c, slot)) {
        editor_hover_clear(c);
        return;
      }
      Rect view_rect{};
      Rect local_rect{};
      if (editor_chip_rect(editor_text_owner(c->slots[slot]), c->slots[slot].shown.node.get(), hit.under - start,
                           &local_rect)) {
        view_rect = editor_in_view(c, slot, local_rect);
      }
      editor_hover_set_target(c, slot, kEditorNoSlot, -1, -1, EditorHoverKind::PageLink, hit.under,
                              hit.under + node->node_size(), view_rect, node->attr("title").str());
      return;
    }
  }
  if (!hit.text || hit.pos < 0) {
    editor_hover_clear(c);
    return;
  }
  i32 start = 0;
  const u32 slot = editor_owner_at(c, hit.pos, &start);
  if (slot == kEditorNoSlot || !c->slots[slot].live || editor_slot_composing(c, slot)) {
    editor_hover_clear(c);
    return;
  }
  ui::Element* owner = editor_text_owner(c->slots[slot]);
  const model::Node* block = c->slots[slot].shown.node.get();
  i32 ofrom = -1, oto = -1;
  Str href;
  Rect local_rect{};
  if (!editor_find_link_at(c, doc, owner, block, hit.local, &ofrom, &oto, &href, &local_rect)) {
    editor_hover_clear(c);
    return;
  }
  const Rect view_rect = editor_in_view(c, slot, local_rect);
  editor_hover_set_target(c, slot, slot, ofrom, oto, EditorHoverKind::Link, start + ofrom, start + oto, view_rect, href);
}

}  // namespace iw::editor::detail
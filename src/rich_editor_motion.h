#pragma once
// Moves that read the layout (part of editor_view.h, which includes this header at its end): Home
// and End to the edges of a visual line, Up and Down keeping a goal x, PageUp and PageDown, and the
// ring of input waiting while the layout is stale.
//
// Visual lines. A textblock lays out as text elements (one per stretch of text between chips),
// each wrapping inside its own box, and chips as inline blocks; a text element that wrapped ends
// its line (ui/layout.h). A move lists the lines of the textblock it reads as items in the owner's
// box (each text line and each chip, in render order) and groups the items whose vertical spans
// overlap into visual lines. Only that textblock is read, and in a textblock without chips (one
// text element) only the lines the move needs: Down from line 10 of a 2,000-line code block reads
// lines 10 and 11, Home and End line 10 (EditorStats::line_scans counts items).
//
// Affinity. A position at a soft wrap, or next to a chip at a line's edge, shows at the end of one
// line or at the start of the next. The model has no affinity, so the view keeps the head's
// (EditorCore::head_upstream): a move that reads the layout predicts its result's, and dispatch
// adopts it when the new head is that position. Any other change of the selection resets it.
//
// Goal x. Up and Down go to the stop nearest a goal x, kept while the selection is the one the
// last vertical move made: through an empty line and back to a long one, the x holds.
//
// Stale layout. Moves read the layout as of the placer's last run. After an edit (until the placer
// has run after the next layout) and while a page move is pending, presses and the keys whose
// commands read the layout, and any input behind a waiting one, wait in a ring and replay in the
// placer's layout effect, in order (EditorStats::replayed_input). A hook reached with a stale layout
// anyway (a plugin binding vertical moves to another key) answers as the model does without a
// layout.
#include "rich_editor_view.h"
#include "model/caret.h"
#include "model/selection.h"

namespace iw::editor::detail {

// The layout shows the document and preedit of the state: the placer ran after both changed.
inline bool editor_laid(const EditorCore* c) {
  return c->laid_doc_changes == c->doc_changes && c->laid_preedit == c->preedit.serial;
}

// The editor whose layout answers a move in `state`: its view's, laid out, no page move pending.
inline EditorCore* editor_laid_core(model::ViewLike* view, const model::EditorState& state) {
  EditorCore* c = view ? (EditorCore*)view->user : nullptr;
  if (!c || !c->ui || !c->view.state || state.doc.get() != c->view.state->doc.get()) return nullptr;
  if (!editor_laid(c) || c->page.active) return nullptr;
  return c;
}

// The item of line i of text element el (laid out as t, its first byte at position base).
inline EditorLineItem editor_text_line(ui::Element* el, const text::TextLayout* t, i32 base, u32 i) {
  const Rect r = el->rect;
  const text::TextLine& line = t->lines[i];
  return {.x0 = r.x0 + line.x,
          .y0 = r.y0 + line.top,
          .x1 = r.x0 + line.x + line.width,
          .y1 = r.y0 + line.top + t->line_height,
          .from = base + (i32)text::text_line_start(t, i).index,
          .to = base + (i32)text::text_line_end(t, i).index,
          .base = base,
          .next = i + 1 < t->lines.len ? base + (i32)text::text_line_start(t, i + 1).index : -1,
          .el = el,
          .line = i};
}

// The item of text element el when its layout has no lines: a caret's height at its start.
inline EditorLineItem editor_text_empty(ui::Element* el, const text::TextLayout* t, i32 base) {
  const Rect r = el->rect;
  const f32 h = max(r.y1 - r.y0, t->line_height);
  return {.x0 = r.x0, .y0 = r.y0, .x1 = r.x0, .y1 = r.y0 + h, .from = base, .to = base, .base = base, .el = el};
}

// The items of text element el (the segment of `len` bytes starting at position `base`): one per
// line of its layout. An empty segment next to a chip adds none (the chip's edges are its stops).
inline bool editor_text_items(EditorCore* c, ui::Document* doc, ui::Element* el, i32 base, u32 len, bool chips) {
  if (!el || el->tag != ui::Tag::Text || el->text.len() != len) return false;
  if (chips && !len) return true;
  const text::TextLayout* t = doc->runtime->text_of(el);
  if (!t) return false;
  if (!t->lines.len) {
    c->items.push(editor_text_empty(el, t, base));
    return true;
  }
  for (u32 i = 0; i < t->lines.len; ++i) c->items.push(editor_text_line(el, t, base, i));
  return true;
}

// The line of t (laid out in el) nearest y in the owner's box, the first of two as near: the one
// a press takes from the full list (editor_hit_row).
inline u32 editor_line_near(const ui::Element* el, const text::TextLayout* t, f32 y) {
  const f32 top = el->rect.y0;
  u32 lo = 0, hi = t->lines.len;  // the first line whose bottom is not above y
  while (lo < hi) {
    const u32 mid = (lo + hi) / 2;
    if (top + t->lines[mid].top + t->line_height < y) lo = mid + 1;
    else hi = mid;
  }
  if (lo == t->lines.len) return lo - 1;
  if (lo == 0) return 0;
  const f32 above = y - (top + t->lines[lo - 1].top + t->line_height);
  const f32 below = top + t->lines[lo].top - y;
  return below < above ? lo : lo - 1;
}

// The lines `want` asks for of text element el, all `len` bytes of a textblock without chips from
// position start: each once, in order, as its own visual line (group: its index in the layout).
// c->item_lines counts them all.
inline bool editor_text_window(EditorCore* c, ui::Document* doc, ui::Element* el, i32 start, u32 len,
                               Slice<const EditorLineWant> want) {
  if (!el || el->tag != ui::Tag::Text || el->text.len() != len) return false;
  const text::TextLayout* t = doc->runtime->text_of(el);
  if (!t) return false;
  if (!t->lines.len) {
    c->items.push(editor_text_empty(el, t, start));
    c->item_lines = 1;
    return true;
  }
  const u32 n = t->lines.len;
  u32 picked[4];
  u32 k = 0;
  for (const EditorLineWant& w : want) {
    const u32 line =
        w.by_y ? editor_line_near(el, t, w.y) : text::text_line_at(t, {(u32)clamp(w.pos - start, 0, (i32)len), w.upstream});
    picked[k++] = line;
    if (w.more > 0 && line + 1 < n) picked[k++] = line + 1;
    if (w.more < 0 && line > 0) picked[k++] = line - 1;
  }
  for (u32 i = 1; i < k; ++i)
    for (u32 m = i; m > 0 && picked[m - 1] > picked[m]; --m) swap(picked[m - 1], picked[m]);
  for (u32 i = 0; i < k; ++i) {
    if (i && picked[i] == picked[i - 1]) continue;
    EditorLineItem it = editor_text_line(el, t, start, picked[i]);
    it.group = picked[i];
    c->items.push(it);
  }
  c->item_lines = n;
  return true;
}

// Lists the visual lines of the textblock `slot` shows (its content starting at `start`) in
// c->items, and their count in c->item_lines. With `want` (at most two) and no chips in the
// textblock, only the lines it asks for (editor_text_window): a move's cost stays the same in a
// block of 20 lines or 2,000. False when the layout cannot say: the owner has not built the
// textblock, its elements do not match its content, or a preedit shows in it.
inline bool editor_line_items(EditorCore* c, u32 slot, i32 start, Slice<const EditorLineWant> want) {
  c->items.clear();
  c->item_lines = 0;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  if (!doc || !doc->runtime || slot >= c->slots.len) return false;
  const EditorBlockSlot& b = c->slots[slot];
  ui::Element* owner = b.live ? b.element.get() : nullptr;
  const model::Node* block = b.shown.node.get();
  if (!owner || !block || !block->is_textblock()) return false;
  const EditorPreedit& pe = c->preedit;
  if (pe.active && pe.from >= start && pe.from <= start + block->content_size()) return false;
  bool chips = false;
  for (const ui::Element* el = owner->first; el && !chips; el = el->next) chips = el->tag == ui::Tag::Span;
  if (!chips && want.len && want.len <= 2) {
    const bool ok = editor_text_window(c, doc, owner->first, start, (u32)block->content_size(), want);
    c->stats.line_scans += c->items.len;
    if (!ok) {
      c->items.clear();
      c->item_lines = 0;
    }
    return ok;
  }
  ui::Element* el = owner->first;
  i32 base = start;
  u32 len = 0;
  bool ok = true;
  block->for_each([&](const model::Node* child, i32 o, i32) {
    if (!ok) return;
    if (editor_texty(child)) {
      len += (u32)child->node_size();
      return;
    }
    ok = editor_text_items(c, doc, el, base, len, chips);
    ui::Element* chip = ok && el ? el->next : nullptr;
    if (!chip || chip->tag != ui::Tag::Span) {
      ok = false;
      return;
    }
    const i32 at = start + o, end = at + child->node_size();
    const Rect r = chip->rect;
    c->items.push({.x0 = r.x0, .y0 = r.y0, .x1 = r.x1, .y1 = r.y1, .from = at, .to = end, .base = at, .el = chip, .chip = true});
    el = chip->next;
    base = end;
    len = 0;
  });
  if (ok) ok = editor_text_items(c, doc, el, base, len, chips);
  c->stats.line_scans += c->items.len;
  if (!ok || !c->items.len) {
    c->items.clear();
    return false;
  }
  // An item joins the visual line before it when their vertical spans overlap by more than half
  // the smaller one's height (a chip sits on the baseline, a little above or below the text).
  u32 group = 0;
  f32 g0 = c->items[0].y0, g1 = c->items[0].y1;
  for (u32 i = 1; i < c->items.len; ++i) {
    EditorLineItem& it = c->items[i];
    const f32 overlap = min(g1, it.y1) - max(g0, it.y0);
    if (overlap > 0 && overlap > 0.5f * min(it.y1 - it.y0, g1 - g0)) {
      g0 = min(g0, it.y0);
      g1 = max(g1, it.y1);
    } else {
      ++group;
      g0 = it.y0;
      g1 = it.y1;
    }
    it.group = group;
  }
  c->item_lines = group + 1;
  return true;
}

// The item showing a caret at pos: the first holding it (upstream: the end of a line) or the last
// (downstream: the start of the next).
inline const EditorLineItem* editor_item_at(const EditorCore* c, i32 pos, bool upstream) {
  const EditorLineItem* found = nullptr;
  for (const EditorLineItem& it : c->items) {
    if (pos < it.from || pos > it.to) continue;
    found = &it;
    if (upstream) break;
  }
  return found;
}

// Whether a caret at pos on visual line `group` shows upstream: the start of the next line holds
// pos too, as at a soft wrap the line's own item tells when the next line is not listed.
inline bool editor_upstream_at(const EditorCore* c, i32 pos, u32 group) {
  const EditorLineItem* down = editor_item_at(c, pos, false);
  if (down && down->group != group) return true;
  for (const EditorLineItem& it : c->items)
    if (it.group == group && !it.chip && it.to == pos && it.next == pos) return true;
  return false;
}

// The stop nearest x (in the owner's box) on visual line `group`: the text layout's hit in the
// text line nearest x, or a chip's nearer edge. -1 without such a line.
inline i32 editor_stop_near(EditorCore* c, u32 group, f32 x, bool* upstream) {
  const EditorLineItem* best = nullptr;
  f32 best_d = 0;
  for (const EditorLineItem& it : c->items) {
    if (it.group != group) continue;
    const f32 d = x < it.x0 ? it.x0 - x : x > it.x1 ? x - it.x1 : 0;
    if (!best || d < best_d) {
      best = &it;
      best_d = d;
    }
  }
  if (!best) return -1;
  i32 pos = best->from;
  if (best->chip) {
    pos = x - best->x0 <= best->x1 - x ? best->from : best->to;
  } else {
    const ui::Document* doc = c->ui->document();
    const text::TextLayout* t = doc->runtime->text_of(best->el);
    if (t && best->line < t->lines.len) {
      const f32 y = t->lines[best->line].top + t->line_height * 0.5f;
      const text::Caret hit = text::text_hit(t, {x - best->el->rect.x0, y});
      pos = clamp(best->base + (i32)hit.index, best->from, best->to);
    }
  }
  *upstream = editor_upstream_at(c, pos, group);
  return pos;
}

// A move's result for the main selection: its head's affinity, and the goal x going with it.
inline void editor_predict(EditorCore* c, const model::Selection& next, bool upstream, f32 goal) {
  c->pred_set = true;
  c->pred_pos = next.head();
  c->pred_upstream = upstream;
  c->goal_next_set = true;
  c->goal_next_x = goal;
  c->goal_next_anchor = next.anchor();
  c->goal_next_head = next.head();
}

// ViewLike::vertical_move: the visual line above or below, in this textblock or the next one in
// document order, at the stop nearest the goal x; a block atom on the way is selected (block_stop,
// as model::vertical_step does). Without a current layout, or for positions it does not show,
// model::vertical_step answers.
inline model::Selection editor_vertical_move(model::ViewLike* view, const model::EditorState& state,
                                             const model::Selection& sel, i32 dir, bool extend) {
  EditorCore* c = editor_laid_core(view, state);
  if (!c || sel.is_all()) return model::vertical_step(sel, dir, extend);
  const bool text = sel.is_text();
  const model::ResolvedPos& pos = text ? sel.head_pos() : dir > 0 ? sel.to_pos() : sel.from_pos();
  const model::ResolvedPos& anchor = text ? sel.anchor_pos() : dir > 0 ? sel.from_pos() : sel.to_pos();
  const i32 depth = model::is_caret_pos(pos) ? model::textblock_depth(pos) : -1;
  if (depth < 0) return model::vertical_step(sel, dir, extend);
  const model::Node* doc = sel.doc();
  const model::Selection& main = state.selection.main();
  const bool is_main = sel.anchor() == main.anchor() && sel.head() == main.head();
  const bool up = is_main && pos.pos == main.head() && c->head_upstream;
  i32 target = -1;
  bool target_up = false;
  f32 goal = 0;
  {
    EditorViewScope scope(c);
    i32 start = 0;
    const u32 slot = editor_owner_at(c, pos.pos, &start);
    EditorMark m;
    // The head's line and the one it moves to.
    const EditorLineWant lines[] = {{.pos = pos.pos, .upstream = up, .more = dir > 0 ? 1 : -1}};
    if (slot == kEditorNoSlot || !editor_caret_rect(c, slot, start, pos.pos, up, &m) ||
        !editor_line_items(c, slot, start, {lines, 1}))
      return model::vertical_step(sel, dir, extend);
    goal = is_main && c->goal_set ? c->goal_x : editor_in_view(c, slot, {m.x0, m.y0, m.x1, m.y1}).x0;
    const EditorLineItem* at = editor_item_at(c, pos.pos, up);
    if (!at) return model::vertical_step(sel, dir, extend);
    const u32 group = at->group, last = c->item_lines - 1;
    if (dir > 0 ? group < last : group > 0) {
      target = editor_stop_near(c, dir > 0 ? group + 1 : group - 1, goal - editor_in_view(c, slot, {}).x0, &target_up);
    } else {
      // The next textblock's first (last) visual line, or a block atom on the way, skipping hidden
      // bodies of collapsed toggles cleanly without trapping the caret.
      model::Selection next =
          model::block_stop(model::resolve(doc, dir > 0 ? pos.after(depth) : pos.before(depth)), dir, false, extend);
      while (next) {
        const model::ResolvedPos hp = next.is_node() ? next.from_pos() : next.head_pos();
        const i32 hd = model::hidden_toggle_depth(hp);
        if (hd < 0) break;
        const i32 edge = dir > 0 ? hp.after(hd) : hp.before(hd) + 1 + hp.node(hd)->first_child()->node_size();
        next = model::block_stop(model::resolve(doc, edge), dir, false, extend);
      }
      if (!next) {
        target = dir > 0 ? pos.end(depth) : pos.start(depth);
      } else if (!next.is_text()) {
        return next;
      } else {
        i32 next_start = 0;
        const u32 next_slot = editor_owner_at(c, next.head(), &next_start);
        const model::Node* next_block = next_slot != kEditorNoSlot ? c->slots[next_slot].shown.node.get() : nullptr;
        // The line showing its start (end).
        const EditorLineWant edge[] = {{.pos = next_start + (dir > 0 || !next_block ? 0 : next_block->content_size())}};
        if (!next_block || !editor_line_items(c, next_slot, next_start, {edge, 1})) return model::vertical_step(sel, dir, extend);
        const u32 line = dir > 0 ? 0 : c->item_lines - 1;
        target = editor_stop_near(c, line, goal - editor_in_view(c, next_slot, {}).x0, &target_up);
      }
    }
  }
  if (target < 0) return model::vertical_step(sel, dir, extend);
  const model::ResolvedPos head = model::snap_caret(model::resolve(doc, target), -1);
  if (head.pos != target) target_up = false;
  model::Selection out = extend ? model::text_between(anchor, head) : model::text_selection(head);
  if (is_main && out) editor_predict(c, out, target_up, goal);
  return out;
}

// ViewLike::line_boundary: the first (dir < 0) or last stop of the visual line showing pos. False
// without a current layout (the command then takes the textblock's edge).
inline bool editor_line_boundary(model::ViewLike* view, const model::EditorState& state, i32 pos, i32 dir, i32* out) {
  EditorCore* c = editor_laid_core(view, state);
  if (!c) return false;
  const i32 head = state.selection.main().head();
  i32 edge = -1;
  bool upstream = false;
  {
    EditorViewScope scope(c);
    i32 start = 0;
    const u32 slot = editor_owner_at(c, pos, &start);
    const bool up = pos == head && c->head_upstream;
    const EditorLineWant line[] = {{.pos = pos, .upstream = up}};
    if (slot == kEditorNoSlot || !editor_line_items(c, slot, start, {line, 1})) return false;
    const EditorLineItem* at = editor_item_at(c, pos, up);
    if (!at) return false;
    const u32 group = at->group;
    for (const EditorLineItem& it : c->items) {
      if (it.group != group) continue;
      if (dir < 0) {
        edge = it.from;
        break;
      }
      edge = it.to;
    }
    upstream = dir > 0 && editor_upstream_at(c, edge, group);
  }
  *out = edge;
  if (pos == head) {
    c->pred_set = true;
    c->pred_pos = edge;
    c->pred_upstream = upstream;
  }
  return true;
}

// ---- Input waiting for the layout

// Keys whose commands read the layout: Up, Down, Home, End, PageUp and PageDown with any
// modifiers, Left and Right with Super (macOS: the line's edges), and Backspace and Delete with a
// modifier (deleting a word or to the line's edge).
inline bool editor_layout_key(platform::Key key, u8 mods) {
  using platform::Key;
  switch (key) {
    case Key::Up:
    case Key::Down:
    case Key::Home:
    case Key::End:
    case Key::PageUp:
    case Key::PageDown: return true;
    case Key::Left:
    case Key::Right: return (mods & platform::ModSuper) != 0;
    case Key::Backspace:
    case Key::Delete: return (mods & (platform::ModCtrl | platform::ModAlt | platform::ModSuper)) != 0;
    default: return false;
  }
}

// Input waits only for a mounted view's layout, and never while the input method composes.
inline bool editor_can_wait(const EditorCore* c) { return c->placer.alive() && !c->view.composing; }

// The presses of key waiting in the ring (EditorCore::downs_waiting); null for a key out of range.
inline u16* editor_downs(EditorCore* c, platform::Key key) {
  return (u32)key < IW_COUNT(c->downs_waiting) ? &c->downs_waiting[(u32)key] : nullptr;
}

// A key press waits when it needs the layout while it is stale, or when input waits already: true
// when it went into the ring.
inline bool editor_wait_key(EditorCore* c, platform::Key key, u8 mods, bool repeat, u64 time_ns) {
  if (!editor_can_wait(c)) return false;
  const bool waiting = c->ring_next < c->ring.len || c->page.active;
  if (!waiting && !(editor_layout_key(key, mods) && !editor_laid(c))) return false;
  EditorViewScope scope(c);
  c->ring.push({.time = time_ns, .key = key, .mods = mods, .repeat = repeat, .types = editor_key_types(key, mods)});
  if (u16* downs = editor_downs(c, key)) ++*downs;
  return true;
}

// A key's release waits behind its press while the press waits, so the page hears them in order:
// Space down waiting behind Down, then Space up, replay as Space down, then Space up. True when it
// went into the ring. A release whose press did not wait (it was handled, or nothing waited) goes
// on live: Space down on a button, a click into the view, Space up releases the button.
inline bool editor_wait_key_up(EditorCore* c, platform::Key key, u8 mods, bool prevented, u64 time_ns) {
  const u16* downs = editor_downs(c, key);
  if (!downs || !*downs) return false;
  EditorViewScope scope(c);
  c->ring.push({.time = time_ns, .key = key, .mods = mods, .release = true, .prevented = prevented});
  return true;
}

// Empties the ring: no input waits, so no key's press either.
inline void editor_ring_clear(EditorCore* c) {
  c->ring.clear();
  c->ring_text.clear();
  c->ring_next = 0;
  for (u16& n : c->downs_waiting) n = 0;
}

// Typed text waits behind waiting input.
inline bool editor_wait_text(EditorCore* c, Str text, u64 time_ns) {
  if (!editor_can_wait(c) || (c->ring_next >= c->ring.len && !c->page.active)) return false;
  EditorViewScope scope(c);
  c->ring.push({.time = time_ns, .text = true, .text_from = (u32)c->ring_text.len(), .text_len = (u32)text.len()});
  c->ring_text.append(text);
  return true;
}

inline void editor_page_land(EditorCore* c);

// Marks a replay (EditorCore::replaying) until it returns, unless the core went in the page's code
// meanwhile. A replay inside another restores the outer one's mark.
struct EditorReplayScope {
  EditorCore* c;
  ui::Ref<EditorCore> self;
  bool saved;
  explicit EditorReplayScope(EditorCore* core) : c(core), self(core->self), saved(core->replaying) { c->replaying = true; }
  ~EditorReplayScope() {
    if (self.ptr()) c->replaying = saved;
  }
  EditorReplayScope(const EditorReplayScope&) = delete;
  EditorReplayScope& operator=(const EditorReplayScope&) = delete;
};

// A replayed key the view leaves unhandled goes on as it would have live. Its capture pass ran when
// it came, and the view's root held it there, so it bubbles from the root: the page's handlers and
// document listeners hear it once, then its default runs unless one of them prevented it (Tab
// moves the focus). Ctrl+S waiting behind Down saves once, from the page's handler. A key's
// release goes on the same way after its press, prevented when a handler before the view's
// prevented it as it came: Space's release clicks the button the replayed Space pressed. False
// when the core went in the page's code.
inline bool editor_replay_unhandled(EditorCore* c, const EditorInput& in) {
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  if (!doc || !root) return true;
  const ui::Ref<EditorCore> self = c->self;
  ui::Event e{.type = in.release ? ui::EventType::KeyUp : ui::EventType::KeyDown,
              .target = root,
              .key = in.key,
              .mods = in.mods,
              .repeat = in.repeat};
  e.time = in.time;
  if (in.prevented) e.prevent_default();
  ui::dispatch_bubbling(doc, e);
  ui::key_default(doc, e);
  return self.ptr() != nullptr;
}

// Lands a pending page move, then replays the waiting input in order. False when an entry still
// waits: for a layout that a replayed edit made stale, or for a page move (the next placer run
// goes on); false too when the core went in the page's code (editor_replay_unhandled). A key that
// types and that a plugin handles drops the text waiting behind it: handled live, it would have
// sent none. A typing Space goes on to nothing, as live: the view stops it, its Text event follows.
// A key's release goes on to the page after its press (editor_replay_unhandled), whatever the view
// did with the press. A replayed key whose handler sets another document (set_state) leaves the
// input after it, which goes on into that document: "a" typed after the page's Ctrl+N lands in the
// new note.
inline bool editor_replay(EditorCore* c) {
  EditorReplayScope replaying(c);
  if (c->page.active) editor_page_land(c);
  while (c->ring_next < c->ring.len) {
    if (c->page.active) return false;
    const EditorInput in = c->ring[c->ring_next];
    const bool down = !in.text && !in.press && !in.release;  // a key's press
    if ((in.press || (down && editor_layout_key(in.key, in.mods))) && !editor_laid(c)) return false;
    ++c->ring_next;
    ++c->stats.replayed_input;
    if (u16* downs = down ? editor_downs(c, in.key) : nullptr; downs && *downs) --*downs;
    if (!c->view.state) continue;
    if (in.press) {
      editor_press_replay(c, in);
    } else if (in.text) {
      editor_text_input(c, sub(c->ring_text.str(), in.text_from, in.text_len), in.time);
    } else if (in.release) {
      if (!editor_replay_unhandled(c, in)) return false;
    } else if (const u32 r = editor_key(c, in.key, in.mods, in.time); r == 1) {
      if (in.types && c->ring_next < c->ring.len && c->ring[c->ring_next].text) ++c->ring_next;
    } else if (r == 0 && !editor_replay_unhandled(c, in)) {
      return false;
    }
  }
  return true;
}

// After the placer ran on a new layout: the waiting input replays (editor_replay), then a drag's
// move waiting for the layout extends the selection. While the input method composes, nothing
// enters the ring (editor_can_wait) but the release of a key waiting from before, so input waiting
// then came before the composition: it replays as not composing (the plugins' keys and input rules
// take it), and the preedit shows again at the selection it leaves, where the input method's next
// change would put it, and the candidate window with it. "x", End and Enter before a frame, then a
// composition: the preedit shows in the new paragraph, not after "x".
inline void editor_motion_placed(EditorCore* c) {
  const ui::Ref<EditorCore> self = c->self;
  const model::StateRef before = c->view.state;
  const bool composing = c->view.composing;
  c->view.composing = false;
  const bool done = editor_replay(c);
  if (!self.ptr()) return;  // the page's code took the editor (editor_replay_unhandled)
  if (composing && !c->ime.composing()) {
    editor_hide_preedit(c);  // a replayed press's hook ended it, while view.composing was off
  } else if (composing) {
    c->view.composing = true;
    if (c->view.state.get() != before.get()) editor_compose(c, c->preedit.text.str(), c->preedit.caret);
  }
  if (!done) return;
  editor_ring_clear(c);
  editor_drag_placed(c);
}

// ---- PageUp and PageDown

// Scrolls the list by the viewport less a line and records where the caret goes: the same place on
// screen (the goal x, the caret's y plus the step). The placer lands it after the new rows are laid
// out. False without a current layout.
inline bool editor_page_start(EditorCore* c, i32 dir, bool extend, u64 time_ns) {
  const ui::VirtualListHandle& l = c->layout;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  ui::Element* root = c->root.get();
  if (!c->view.state || !l.alive() || !c->placer.alive() || !doc || !root || c->view.composing) return false;
  if (!editor_laid(c) || c->page.active) return false;
  EditorViewScope scope(c);
  const i32 head = c->view.state->selection.main().head();
  i32 start = 0;
  const u32 slot = editor_owner_at(c, head, &start);
  EditorMark m;
  const bool caret = slot != kEditorNoSlot && editor_caret_rect(c, slot, start, head, c->head_upstream, &m);
  const f32 line = caret ? m.y1 - m.y0 : 24;
  const f64 step = max<f64>(line, l.viewport_height() - line);
  f64 y = l.scroll_offset();
  f32 x = 0;
  if (caret) {
    const Rect v = editor_in_view(c, slot, {m.x0, m.y0, m.x1, m.y1});
    x = c->goal_set ? c->goal_x : v.x0;
    u32 row = slot;
    while (c->slots[row].parent != kEditorNoSlot) row = c->slots[row].parent;
    const u32 index = c->slots[row].index;
    ui::Element* row_el = index != kEditorNoRow ? l.row_element(index) : nullptr;
    if (row_el) {
      const f32 center = ui::element_box(root, doc).border.y0 + (v.y0 + v.y1) * 0.5f;
      y = l.row_offset(index) + (f64)(center - ui::element_box(row_el, doc).border.y0);
    }
  }
  c->page = {.active = true, .extend = extend, .dir = (i8)(dir > 0 ? 1 : -1), .time = time_ns, .y = y + dir * step, .x = x};
  l.scroll_by(dir * step);
  editor_tick(c->placer);
  return true;
}

// Lands a page move: the stop under its point in the rows now laid out (editor_hit_content), in one
// transaction (Shift extends from the anchor). A row not rendered yet gets another placer run or
// three; then the move is dropped.
inline void editor_page_land(EditorCore* c) {
  EditorPage& page = c->page;
  if (!c->view.state || !c->layout.alive() || !c->keys.len) {
    page.active = false;
    return;
  }
  const model::StateRef keep = c->view.state;
  const model::Node* d = keep->doc.get();
  EditorHit hit;
  bool found = false;
  {
    EditorViewScope scope(c);
    found = editor_hit_content(c, page.y, page.x, &hit);
  }
  if (!found) {
    if (page.retries++ < 3) editor_tick(c->placer);
    else page.active = false;
    return;
  }
  page.active = false;
  const model::Selection& main = keep->selection.main();
  const bool text = main.is_text();
  const model::ResolvedPos& anchor = text ? main.anchor_pos() : page.dir > 0 ? main.from_pos() : main.to_pos();
  model::Selection next;
  if (hit.text) {
    const model::ResolvedPos head = model::resolve(d, hit.pos);
    next = page.extend ? model::text_between(anchor, head) : model::text_selection(head);
  } else {
    const model::Selection near = model::selection_near(model::resolve(d, hit.block), 1);
    next = page.extend && near ? model::text_between(anchor, near.head_pos()) : near;
  }
  if (!next || next.eq(keep->selection)) return;
  editor_predict(c, next, hit.upstream && next.head() == hit.pos, page.x);
  EditorEventScope time(c, page.time);
  EditorModelScope scope(c);
  model::Transaction tr = keep->tr();
  tr.set_selection(next);
  tr.scroll_into_view();
  editor_dispatch(c, tr, c->site);
}

}  // namespace iw::editor::detail

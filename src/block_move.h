#pragma once
// Block move: Alt-Up moves the top-level blocks the selection touches above the block before them,
// and Alt-Down below the block after them (also Edit > Move block up and Move block down). With the
// caret in "b" of the blocks "a", "b", "c", Alt-Up gives "b", "a", "c" with the caret at its place
// in "b", and Mod-z gives "a", "b", "c" back. The move is its own undo step: after typing x in "b",
// Alt-Up then Mod-z keeps the x. A list, quote or table moves whole, as the one top-level block it
// is: an item does not move within its list. The first block does not move up, nor the last one
// down. Dragging a block waits for the view's block geometry (L5).
#include "model/commands.h"
#include "model/history.h"
#include "model/selection.h"

namespace editor_app {

using namespace iw;

// The top-level blocks [*first, *last] a text or node selection touches; false for the other kinds
// (a gap cursor, a cell selection, several cursors). A node selection of a top-level block ends
// after it, at the next block's index.
inline bool selected_blocks(const model::Selection& sel, i32* first, i32* last) {
  if (!sel.is_text() && !sel.is_node()) return false;
  const model::ResolvedPos& to = sel.to_pos();
  *first = sel.from_pos().index(0);
  *last = to.depth ? to.index(0) : to.index(0) - 1;
  return *first <= *last;
}

// Moves the selection's blocks past the block before them (self.a -1) or after them (1) in one
// step, the selection with them.
inline bool move_blocks_run(const model::Command& self, const model::EditorState& state, const model::DispatchFn* dispatch,
                            model::ViewLike*) {
  const model::Selection& sel = state.selection;
  i32 first = 0, last = 0;
  if (!selected_blocks(sel, &first, &last)) return false;
  const model::Fragment& blocks = state.doc->content();
  const bool up = self.a < 0;
  const i32 other = up ? first - 1 : last + 1;
  if (other < 0 || other >= blocks.child_count()) return false;
  return model::commit(state, dispatch, [&](model::Transaction& tr) {
    const model::Node* passed = blocks.child(other);
    const model::Fragment run = blocks.slice_children(first, last + 1);
    const i32 from = blocks.offset_at(up ? other : first);
    const i32 to = blocks.offset_at(up ? last + 1 : other + 1);
    if (!tr.replace_with(from, to, up ? run.add_to_end(passed) : run.add_to_start(passed))) return false;
    const i32 d = up ? -passed->node_size() : passed->node_size();
    const model::Node* doc = tr.doc.get();
    tr.set_selection(sel.is_node() ? model::node_selection(doc, sel.from() + d)
                                   : model::text_selection(doc, sel.anchor() + d, sel.head() + d));
    model::close_history(tr);
    return true;
  });
}

// Alt-Up (dir -1) and Alt-Down (dir 1).
inline model::Command move_blocks(i32 dir) { return model::Command{.run = move_blocks_run, .a = dir, .multi = true}; }

// The moves as commands, for the Edit menu: moveBlockUp and moveBlockDown.
inline model::PluginRef block_move_plugin() {
  const model::NamedCommand commands[] = {{"moveBlockUp", move_blocks(-1)}, {"moveBlockDown", move_blocks(1)}};
  model::PluginSpec spec;
  spec.name = "editor-app-block-move";
  spec.commands = {commands, IW_COUNT(commands)};
  spec.edit_only = true;
  return model::plugin_create(spec);
}

}  // namespace editor_app

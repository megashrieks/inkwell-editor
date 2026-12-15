#pragma once
// The editor app's plugins: the model plugins (src/model/plugins) it installs, in order, and the
// app's own keymap over them. They decide what the document can hold and what each key does; the
// menus (editor_app.h) list only the commands they register.
//
//   editor --plugins all     the full set: headings, marks, lists, quotes, code blocks, toggles and
//                            callouts, images, tables, links, @ mentions, [[ page links, the /
//                            menu's trigger, markdown shortcuts
//   editor --plugins none    paragraphs, headings and plain text, with undo: the base each plugin is
//                            compared to
//
// The app's keymap runs first (priority 1000): Mod-Shift-x strikes through, as Mod-Shift-s is Save As
// (document.h) rather than the marks plugin's strike; Alt-Up and Alt-Down move blocks (block_move.h),
// with both sets.
#include "block_move.h"
#include "editor/editor_highlight.h"
#include "model/history.h"
#include "model/keymap.h"
#include "model/plugins/basics.h"
#include "model/plugins/code.h"
#include "model/plugins/links.h"
#include "model/plugins/lists.h"
#include "model/plugins/quote.h"
#include "model/plugins/tables.h"
#include "model/plugins/toggle.h"
#include "model/state.h"
#include "page_link.h"

namespace editor_app {

using namespace iw;

enum class PluginSet : u8 { All, None };

// "all" or "none"; false for anything else.
inline bool parse_plugin_set(Str name, PluginSet* out) {
  if (name == Str("all")) *out = PluginSet::All;
  else if (name == Str("none")) *out = PluginSet::None;
  else return false;
  return true;
}

// The keys the app binds itself, over the plugins' own.
inline Slice<const model::KeyBinding> app_keys() {
  static const model::KeyBinding keys[] = {
      {"Mod-Shift-x", model::toggle_mark("strike")},
      {"Alt-Up", move_blocks(-1)},
      {"Alt-Down", move_blocks(1)},
  };
  return {keys, IW_COUNT(keys)};
}

// Cycles the variant of the innermost callout containing the selection.
inline bool cycle_enclosing_callout_run(const model::Command&, const model::EditorState& state,
                                        const model::DispatchFn* dispatch, model::ViewLike* view) {
  const model::NodeType* type = state.schema()->node_type("callout");
  if (!type) return false;
  const model::ResolvedPos& from = state.selection.from_pos();
  for (i32 d = from.depth; d > 0; --d) {
    if (from.node(d)->type == type) {
      if (!dispatch) return model::run_command(model::cycle_callout(from.before(d), 1), state, nullptr, view);
      const model::DispatchFn wrapped = [dispatch](model::Transaction& tr) {
        model::close_history(tr);
        (*dispatch)(tr);
      };
      return model::run_command(model::cycle_callout(from.before(d), 1), state, &wrapped, view);
    }
  }
  return false;
}

inline constexpr model::Command cycle_enclosing_callout() {
  return model::Command{.run = cycle_enclosing_callout_run};
}

// Exposes keyboard shortcuts and named command for cycling/unwrapping the enclosing callout.
inline model::PluginRef callout_actions_plugin() {
  static const model::NamedCommand commands[] = {{"cycleCallout", cycle_enclosing_callout()}};
  static const model::KeyBinding keys[] = {
      {"Mod-Alt-v", cycle_enclosing_callout()},
      {"Mod-Alt-u", model::unset_callout()},
  };
  model::PluginRef keymap =
      model::keymap_plugin({keys, IW_COUNT(keys)}, {.name = "callout-actions-keymap", .priority = 106, .edit_only = true});
  model::PluginSpec spec;
  spec.name = "editor-app-callout-actions";
  spec.plugins = {&keymap, 1};
  spec.commands = {commands, IW_COUNT(commands)};
  spec.edit_only = true;
  return model::plugin_create(spec);
}

// The plugins of a set, in the order they run.
inline void make_plugins(PluginSet set, Array<model::PluginRef>& out) {
  out.push(model::blocks_plugin());
  if (set == PluginSet::All) {
    // @ starts a mention of a person; full names have spaces.
    static const model::MentionTrigger kTriggers[] = {{.trigger = "@", .kind = "user", .allow_spaces = true}};
    out.push(model::marks_plugin());
    out.push(model::history_plugin());
    out.push(model::markdown_shortcuts_plugin());
    out.push(model::lists_plugin());
    out.push(model::quote_divider_plugin());
    out.push(model::code_block_plugin());
    out.push(editor::code_highlight_plugin());
    out.push(model::toggle_callout_plugin());
    out.push(callout_actions_plugin());
    out.push(model::images_plugin());
    out.push(model::tables_plugin());
    out.push(model::links_plugin());
    out.push(model::mention_plugin({.triggers = {kTriggers, IW_COUNT(kTriggers)}}));
    out.push(page_link_plugin());
    out.push(slash_plugin());
  } else {
    out.push(model::history_plugin());
  }
  out.push(block_move_plugin());
  out.push(model::keymap_plugin(app_keys(), {.name = "editor-app-keymap", .priority = 1000, .edit_only = true}));
}

}  // namespace editor_app

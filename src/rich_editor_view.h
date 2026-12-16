#pragma once
// The editor view: renders a model::EditorState as one keyed row per top-level block and drives it
// as a model::ViewLike, so commands, keymaps, input rules and plugins work on it.
//
//   static model::StateRef notes_state() {
//     model::PluginRef plugins[] = {model::blocks_plugin(), model::history_plugin(), model::marks_plugin(),
//                                   model::mention_plugin(), model::markdown_shortcuts_plugin()};
//     return model::state_create({.plugins = {plugins, IW_COUNT(plugins)}});
//   }
//   ui::Node* notes() {
//     editor::EditorHandle ed = editor::use_editor(notes_state);
//     return ui::div("flex flex-col gap-2 p-4",
//                    ui::el(ui::Tag::Button, "", "Undo")->on_click([ed] { ed.run(model::undo()); }),
//                    editor::editor_view(ed, {.classes = "h-64 w-full"}));
//   }
//
// Input. A key press goes to the plugins' handle_key_down hooks in priority order
// (model::dispatch_key_down: keymaps, then lower priorities); a handled key is consumed. Typed text
// goes to the handle_text_input hooks (input rules) first, then replaces the selection, stamped
// with the event's time so history groups a typed word into one undo step. A read-only view
// (EditorViewProps::editable false) applies only the selection changes keys make: a transaction
// from a key or typed text that would change the document is dropped, whichever plugin built it
// (EditorStats::refused). Code can still change the document (EditorHandle::dispatch and run).
// The model refuses typing into a node whose type is not editable (NodeSpec::editable): the state
// stays as it was, and keys still move the selection through it.
//
// Rendering. A textblock is a row of text elements with color runs, one per stretch of text between
// inline nodes. Spaces keep their width at a line's end too (whitespace-break-spaces): a caret after
// typed spaces moves with them, and the space before a chip shows. An inline node other than text
// and hard breaks (a mention) is an atomic chip on the accent background: the caret and typed text
// never land inside it. A chip of a type that does not wrap (NodeSpec::wrappable; atoms by default)
// keeps its label on one line and moves whole to the next line when it does not fit; a label wider
// than the whole line ends in an ellipsis. Marks style their text's run (text/color_run.h) and keep
// the text's color: strong draws one weight step bolder (in "a **b** c", b is bold in the text's
// color), em slants, code takes the theme's mono face, sub and superscript draw smaller off the
// baseline, underline and strike draw lines. Only a link (its color and an underline) and a
// highlight (its color) change the color. Toggling strong, code or a script lays the text out
// again; the other marks only repaint. Nested blocks indent, each a keyed component of its own;
// leaf blocks show as a chip of their text. A code block (NodeType code) looks like the library's
// CodeBlock: 13 px mono text on 20 px lines in a bordered, rounded bg-code frame, its long lines
// wrapping inside the padding (editor_textblock_classes); the caret and the selection stay inside
// the frame.
//
// Placeholder. EditorViewProps::placeholder shows a muted hint in empty textblocks, one line cut
// with an ellipsis: its text while the whole document is one empty block of the schema's default
// type, block_text's for other empty textblocks, only in the block showing the caret with
// only_current. A read-only view shows none unless only_editable is false. It is not content: saves
// and copies leave it out, the caret, moves and presses never see it, and the block keeps its
// height. Assistive technology skips it (aria-hidden); the core keeps the text. The check is O(1)
// per transaction, block_text runs only for empty textblocks that render, and while hidden it
// allocates nothing.
//
// Theme. The link, highlight and composition colors come from the document's palette rows
// (ui::Theme::set_row): a link draws the primary-text column, #176557 light and #93D9BF dark under
// Inkwell, #2563EB and #60A5FA under Blue. A theme change renders the view and only the blocks that
// draw one of those colors again (on 200 paragraphs with a link in every tenth: 4 of the 40 mounted
// rows), without layout; a light or dark switch renders no block. The view reads the theme
// (ui::use_theme), which opts its runtime into managed root classes (Runtime::theme): set the
// root's own classes with rt.theme.set_root_classes.
//
// Updates. A transaction re-renders only the rows whose top-level block changed: the view compares
// the documents' shared prefix and suffix (O(log n) after a local edit) and re-keys the blocks
// inserted and removed. Untouched rows do no work (EditorStats::rows_rendered). Inside a changed
// row only the nested blocks that changed build again (EditorStats::blocks_rendered): typing in the
// last item of a 2,000-item list builds the list, the item and its paragraph. The list still lists
// its 2,000 children for the diff, each skipped by a compare of its props.
//
// Scrolling. Offsets are logical px down the view's content: EditorHandle::scroll_offset is the
// one at the view's top edge and block_top(i) where top-level block i starts, so a block whose top
// is 420 shows 120 px below the view's top edge while the view is scrolled to 300.
// scroll_to_block(i) brings block i to the top (as far as scroll_max() allows) and
// EditorViewProps::on_scroll tells of each move, at most once a frame. An outline beside the view
// marks the last heading at or above the top:
//   u32 active = ui::kNoIndex;  // heading_blocks: the headings' top-level block indexes, in order
//   for (u32 i = 0; i < heading_blocks.len && ed.block_top(heading_blocks[i]) <= ed.scroll_offset(); ++i) active = i;
// (a binary search over the same tops when there are many).
//
// Positions. EditorHandle::point_at maps a model position to (block, textblock, segment, byte) and
// pos_at maps back: a binary search over the top-level blocks, one per container on the way down,
// then a walk of one textblock's inline nodes.
//
// Caret. A cursor shows as a caret where the text layout puts it, one line box tall and caret_width
// wide, in the textblock showing the head. It blinks like a text field's caret and hides while the
// view is not focused and on a range (a preedit over the range shows one). A move inside a
// textblock and a blink only translate the caret's two elements (no render, no layout:
// EditorStats::mark_translates); a move to another textblock renders the two textblocks' owners.
// EditorHandle::caret_box says where the caret is, coords_at_pos where a caret at any position
// would be. A node selection shows no caret: a ring inside the selected chip, or over the selected
// block. A gap cursor (between two blocks where text cannot go, before a table) shows as a 20 x 2
// bar at the top of the block after it (the bottom of the block before it at the end), blinking
// like the caret.
//
// Moves. Left and Right step by graphemes (and words with Ctrl, Option on macOS) as the model says.
// Home and End go to the edges of the visual line the head shows on, Up and Down to the stop
// nearest a goal x on the visual line above or below (in the textblock or the next one), PageUp and
// PageDown by the viewport less a line, keeping the caret's place on screen. These read the layout:
// a key needing it while an edit has not been laid out yet waits, and replays after the next
// layout, in order with the input behind it (EditorStats::replayed_input). A waiting key's release
// waits behind it, so the page hears Space down, then Space up, and a button the replayed Space
// pressed is clicked.
//
// Mouse. A press puts the caret at the stop nearest the pointer: the row at its height, the nested
// block there, the visual line nearest it and the stop nearest its x on that line, so a press right
// of a line or in a list's indentation lands at the line's end or start. A press on a chip or a
// block atom selects it as a node; a double click selects a word (or a chip), a triple click the
// textblock; Shift extends the selection from its anchor. Dragging extends by the press's unit, and
// the list scrolls while the pointer is above or below it. A press while an edit waits for its
// layout waits too, in order with the keys. EditorHandle::pos_at_point says which position a point
// of the view shows.
//
// Hooks. Plugins give the caret, the selection and node frames their own classes, take presses on
// their own nodes before the view handles them, and add color runs to the text of the textblocks
// (editor_hooks.h: a checkbox toggling on a press, each "TODO" in red).
//
// Input methods. While the view has the focus, an input method composes in it (ui::use_ime on its
// root): the preedit shows in place of the selection (at its start when it spans textblocks) in
// the ring color, with a caret at the input method's caret, and the candidate window follows that
// caret. Meanwhile the keymap and input rules leave the keys it passes on alone
// (model::KeyEvent::composing), and the commit goes in as typed text does (input rules, else one
// transaction replacing the selection). A primary press commits first, then moves the caret.
// Composing "ka" after "Ask " shows "Ask ka"; committing U+304B inserts it. Input waiting for the
// layout when a composition starts came before it: it replays as typed (the keymap takes it), and
// the preedit and the candidate window move to the selection it leaves. A read-only view
// turns input methods off. set_preedit shows text from elsewhere the same way (a decoration in
// its textblock: the document does not change).
//
// Cost against hand-written code: one component per mounted row and per nested block in it, each
// with a registry slot the view finds by its key in O(1), 8 bytes a top-level block for its row
// key (and a nested block for its key), one placer component and a fixed core per editor, and a
// component of two elements for the caret. A decoration hook adds 8 bytes per registry slot (its
// cache word) and one call per textblock render. Steady-state typing and caret moves allocate
// nothing in the view (EditorStats::view_allocs); allocations of the model's own work are counted
// apart (model_allocs).
//
// Misuse is logged in debug builds as "editor: what (file:line); fix" and counted in every build
// (editor_misuse_count, editor_last_misuse): a handle without an editor, top-level block indexes
// past the document (block_top, scroll_to_block), an init returning no state,
// a second view of one editor, a transaction built from another state, positions or points outside
// the document, preedit ranges crossing blocks, chips or characters, caret widths not above 0,
// points of the view that are not finite, plugin hooks without a hook function, a decoration hook
// keeping a cache without a drop and, in debug builds, decoration runs out of order, empty or past
// their block.
#include "editor/block_viewport.h"
#include "editor/editor_hooks.h"
#include "media.h"
#include "model/commands.h"
#include "model/history.h"
#include "model/model.h"
#include "model/plugins/basics.h"
#include "model/plugins/lists.h"
#include "model/plugins/tables.h"
#include "model/plugins/toggle.h"
#include "model/state.h"
#include "text/color_run.h"
#include "text/text_layout.h"
#include "ui/components/callout.h"
#include "ui/components/input.h"
#include "ui/components/menu.h"
#include "ui/icons.h"
#include "ui/images.h"
#include "ui/paint.h"
#include "ui/runtime.h"
#include "ui/text_input.h"
#include "ui/theme.h"

namespace iw::editor {

// A place in the rendered text: top-level block `block`; the textblock in it, as the offset where
// its content starts from the start of block's content (0 when block is the textblock); the
// textblock's text element `segment` (in render order) and a UTF-8 byte offset into that element's
// text. A textblock has one segment more than it has chips: "Ask @Dana about it" renders "Ask ",
// the chip, then " about it", so the chip's edges are {b, 0, 0, 4} and {b, 0, 1, 0}. In a list,
// the first item's paragraph is textblock 2 (the item opens at 0, the paragraph at 1): its text
// starts at {b, 2, 0, 0}. A hard break is "\n" in its segment. Bytes count document text only (a
// preedit shown in the row is not counted).
struct EditorPoint {
  u32 block = 0;
  u32 textblock = 0;
  u32 segment = 0;
  u32 byte = 0;
  bool operator==(const EditorPoint&) const = default;
};

// Counters for tests and reports.
struct EditorStats {
  u64 rows_rendered = 0;    // block rows rendered, mounts included
  u64 rows_mounted = 0;     // of those, first renders: new blocks and rows scrolling into the list's window
  u64 blocks_rendered = 0;  // blocks built: a rendered row's block, then the nested blocks that changed
  u64 transactions = 0;     // transactions applied through the view
  u64 model_allocs = 0;     // heap allocations of key, text and command handling, the view's excluded
  u64 view_allocs = 0;      // heap allocations of the view itself (keys, slots, rendering)
  u64 map_visits = 0;       // nodes point_at and pos_at looked at
  u64 refused = 0;          // document changes from keys or typed text that a read-only view dropped
  // Caret and selection marks: a placer finds the mounted blocks the selection touches after each
  // state change (and when a row mounts, or the view's width changes).
  u64 caret_placements = 0;  // placer runs that found the selection head's mounted textblock, or a gap cursor's block
  u64 caret_blinks = 0;      // the caret showing or hiding as it blinks (a translation each, no render)
  u64 mark_renders = 0;      // mark components rendered: a caret or selection rect entering a block's owner
  u64 mark_translates = 0;   // translations of mark elements: a move sets two, a blink one
  u64 sel_relayouts = 0;     // owners the placer rendered again in a frame they rendered in
  // Moves that read the layout (Home, End, Up, Down, PageUp, PageDown), and selection rects. A
  // textblock without chips has only the lines needed read: Down from line 10 of a 2,000-line code
  // block reads lines 10 and 11 (editor_line_items).
  u64 line_scans = 0;      // laid-out lines and chips read: the items of the textblocks moved in, or a range covers in part
  u64 replayed_input = 0;  // keys, their releases, text and presses that waited for a stale layout, replayed after the next one
  // Boxes a press, a drag, a page move's landing or pos_at_point looked at: the row at the point,
  // then the children of each container on the way down (a binary search over their tops).
  u64 hit_visits = 0;
  u64 decoration_calls = 0;  // decoration runs hooks asked (editor_hooks.h): one per hook per textblock render
  // A range covering a container whole paints one overlay under the container's content, so each
  // block in it that paints its own background (a code block) gets a full mark of its own. The walk
  // to them steps only through the children holding some: 0 steps in a list of 2,000 paragraphs, 2
  // (the item, then the block) for one code block in its item 1,000.
  u64 opaque_steps = 0;
};

// Text an empty textblock shows until something is typed in it, muted and cut to one line with an
// ellipsis. It is painted only: saves, copies, the caret and its moves never see it, and the block
// keeps its height. text shows while the whole document is one empty block of the schema's
// default type (a paragraph); block_text gives other empty textblocks theirs (empty: none). It
// gets the node alone and runs only when that block renders, and its result is copied at once.
//
//   static Str hint(const model::Node* block) {
//     return block->type->name == "heading" ? Str("Heading") : Str();
//   }
//   editor::editor_view(ui, ed, {.classes = "h-64 w-full",
//                                .placeholder = {.text = "Start writing", .block_text = hint}});
struct EditorPlaceholder {
  Str text;
  Str (*block_text)(const model::Node* textblock) = nullptr;
  Str (*current_block_text)(const model::Node* textblock) = nullptr;
  bool only_current = false;  // only in the textblock showing the caret
  bool only_editable = true;  // none while the view is read-only
};

enum class EditorHoverKind : u8 { None, Link, PageLink };

// The hovered external link or page-link chip under the pointer, in view coordinates.
struct EditorHover {
  EditorHoverKind kind = EditorHoverKind::None;
  i32 from = -1;
  i32 to = -1;
  Rect rect{};
  String value;  // href for Link, title for PageLink
};

struct EditorViewProps {
  Str classes;           // the view's box; give it a definite height ("h-64", "flex-1 min-h-0")
  Str label = "Editor";  // accessible name of the textbox
  // The view scrolled, whatever moved it (the wheel, keys, the caret coming into view,
  // EditorHandle::scroll_to_block, a clamp when the content or the view shrinks): called at the start
  // of the next frame, once for all the moves of a frame, never for a scroll that moves nothing.
  // Read EditorHandle::scroll_offset in it (see Scrolling at the top).
  Fn<void()> on_scroll{};
  // Called whenever the hovered link or page-link chip changes (or clears).
  Fn<void()> on_hover_change{};
  // Called when the document changes via editor_adopt (replaced=false) or set_state (replaced=true).
  Fn<void(bool)> on_doc_change{};
  // Called when pointer drag, table/image resize, or IME composition starts or ends.
  Fn<void()> on_interaction_change{};
  // Called after editor_placer finishes updating caret and selection mark geometry.
  Fn<void()> on_placed{};
  // Called on ContextMenu events on the document surface.
  Fn<void(ui::Event&)> on_context_menu{};
  // Called by a code block's Copy button to copy plain code text to the clipboard.
  Fn<bool(Str)> on_copy_code{};
  // Directory of the open document for resolving relative image/attachment paths (empty if unsaved).
  Str doc_dir;
  // Called by an attachment card's Open / Reveal buttons with the raw href attribute.
  Fn<void(Str)> on_open_attachment{};
  Fn<void(Str)> on_reveal_attachment{};
  // false: keys only move the selection (keymaps marked edit_only are skipped, any other document
  // change from a key or typed text is dropped) and typing inserts nothing
  bool editable = true;
  // true while a modal dialog (save prompt, theme picker, drop confirm, etc.) is open above the view
  bool modal_open = false;
  // The caret blinks like a text field's (ui::TextInputOptions): shown for caret_blink_ms, then
  // hidden as long, from the latest state change or focus (0: the platform's; < 0: no blinking),
  // and stays shown after caret_blink_stop_ms without a change (0: the platform's).
  f64 caret_blink_ms = 0;
  f64 caret_blink_stop_ms = 0;
  f32 caret_width = 1;  // logical px, at least one device px
  EditorPlaceholder placeholder;  // none by default
};

namespace detail {

inline u32 g_editor_misuses = 0;
inline char g_editor_misuse_text[384] = {};

inline const char* editor_file_name(const char* path) {
  const char* name = path ? path : "";
  for (const char* p = name; *p; ++p)
    if (*p == '/' || *p == '\\') name = p + 1;
  return name;
}

inline void editor_misuse(const ui::Site& site, const char* fix, const char* what, ...) IW_PRINTF(3, 4);
inline void editor_misuse(const ui::Site& site, const char* fix, const char* what, ...) {
  String text;
  text.append("editor: ");
  va_list args;
  va_start(args, what);
  text.vappendf(what, args);
  va_end(args);
  text.appendf(" (%s:%u); %s", editor_file_name(site.file), site.line, fix);
  const usize n = min<usize>(text.len(), sizeof(g_editor_misuse_text) - 1);
  memcpy(g_editor_misuse_text, text.c_str(), n);
  g_editor_misuse_text[n] = 0;
  if (++g_editor_misuses <= 8 && IW_DEBUG) log_info("%s", g_editor_misuse_text);
}

constexpr u32 kEditorNoRow = 0xFFFFFFFF;
constexpr u32 kEditorNoSlot = 0xFFFFFFFF;

// The composition. marks: the marks it draws with (editor_preedit_marks), kept from one render to the
// next, so that a set no text holds is interned once per composition, not at every change: strong
// alone, right after the strong link in "see [**docs**](x) now". A mark set does not hold its schema
// and its release reads it: marks_schema holds it, declared first so that marks goes first. Both go
// when the composition ends (editor_drop_preedit_marks).
struct EditorPreedit {
  bool active = false;
  i32 from = 0, to = 0;
  u64 key = 0;     // the row showing it
  u32 serial = 0;  // bumped at every change, so the nested block showing it renders again
  u32 caret = 0;   // the input method's caret, a byte offset into text: "ka" with 1 shows k|a
  String text;
  model::SchemaRef marks_schema;
  model::MarkSetRef marks;
};

// Lets go of the composition's marks, then of their schema, so that an ended composition keeps no
// old schema alive (set_state to a new schema frees the old one).
inline void editor_drop_preedit_marks(EditorPreedit& pe) {
  pe.marks = model::MarkSetRef();
  pe.marks_schema = model::SchemaRef();
}

// What a row or nested block component built last: its node, kept alive so that an equal pointer
// is the same node, and a key per child when it is a container. Nodes do not keep their schema
// alive, and the state that did can go first (set_state to a new schema, use_editor's component
// unmounting before a view outside it): schema holds it, declared first so that node goes first.
struct EditorShown {
  model::SchemaRef schema;
  model::NodeRef node;
  Array<u64> keys;
};

// A caret, selection or frame mark a block shows, in the block's box. The placer computes them;
// the block's owner renders a component per caret or partial mark (editor_mark: a box clipping to
// the block and a fill in it) and the placer moves the two elements, so a moved mark repaints
// without a render. A full mark (a range covers the whole block) is one overlay as large as the
// block, needing no rect; a covered mark (chips a range selects) and a frame (a node selection)
// render no component: the owner draws the chips in the selection's color, or a ring on the framed
// node.
enum class EditorMarkKind : u8 { none, caret, full, partial, frame, covered };
struct EditorMark {
  EditorMarkKind kind = EditorMarkKind::none;
  bool bound = false;   // its component bound box and fill
  bool hidden = false;  // the fill sits outside the box: a caret blinking off or out of focus
  bool extra = false;   // a caret of a multi selection's other part: shown while focused, not blinking
  bool gap = false;     // a gap cursor bar (owned by the outer block container, not inner code content)
  i32 at = -1;   // a frame's node or a covered mark's first chip: its offset in the block's content (-1: the block)
  i32 end = -1;  // a covered mark's last chip
  u32 look = 0;  // a hash of the classes plugins give it (editor_hooks.h), 0 for the defaults
  f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // in the block's border box, logical px
  // The block's padding box it was placed in (editor_padding_box): its top left in the border box
  // and its size. Box and fill are as large and translate by it; a code block's 1 px border puts it
  // at (1, 1), 2 px smaller than the block each way.
  f32 px = 0, py = 0;
  f32 w = 0, h = 0;
  ui::detail::PaintRef box, fill;
};
// A drawn mark keeps its component (or its ring, or its chips' classes) for a mark of the same kind
// and look on the same nodes.
inline bool editor_mark_same(const EditorMark& a, const EditorMark& b) {
  return a.kind == b.kind && a.gap == b.gap && a.at == b.at && a.end == b.end && a.look == b.look;
}

// The registry slot of a mounted owner: a row (parent kEditorNoSlot) or a nested block component.
// Found by key through EditorCore::slot_of_key; freed slots are reused, so scrolling rows in and
// out allocates nothing after warm-up.
struct EditorBlockSlot {
  u64 key = 0;
  u32 parent = kEditorNoSlot;   // the slot of the owner showing the parent block
  u32 index = kEditorNoRow;     // a row's top-level block (kEditorNoRow once the block is gone)
  u32 row_pos = kEditorNoSlot;  // a row's place in EditorCore::row_slots
  u32 mark_first = 0;           // the block's marks: EditorCore::marks[mark_first, + mark_count)
  u32 mark_count = 0;
  ui::StateHandle<u32> tick;          // renders the owner again
  ui::Ref<ui::Element*> element;      // the block's outer element, bound by the owner
  ui::Ref<ui::Element*> text_element; // inner text surface for framed code blocks (null otherwise)
  EditorShown shown;              // what the owner built last
  Array<EditorMark> drawn;        // the marks the owner rendered components for, as last moved
  Array<Rect> code_rects;         // measured inline-code pill rects in the owner's padding box
  Array<Rect> hl_rects;           // measured highlight background rects in the owner's padding box
  u64 placed = 0;                 // the placer run that set the marks
  u64 rendered_frame = 0;         // the frame the owner last rendered in
  u64 rendered_change = 0;        // EditorCore::changes when the owner last rendered (editor_deco_resolve)
  // The mounted blocks painting their own background (editor_opaque) in this block and under it,
  // and the child slots holding some, linked through their opaque_next and opaque_prev: a full
  // mark walks only those (editor_place_opaque). opaque_parent is the slot whose list this one is
  // in while its count is not 0: parent, or kEditorNoSlot for a row and once parent is freed.
  u32 opaque_count = 0;
  u32 opaque_first = kEditorNoSlot;
  u32 opaque_next = kEditorNoSlot, opaque_prev = kEditorNoSlot;
  u32 opaque_parent = kEditorNoSlot;
  u32 code_pos = kEditorNoSlot;   // index in EditorCore::code_slots when has_code is true
  bool opaque = false;  // the block it shows paints its own background
  bool has_code = false;          // textblock contains an inline code mark
  bool listed = false;            // in EditorCore::marked
  bool live = false;
};

// A laid-out line of a textblock's text element, or a chip (editor_motion.h): its box in the
// owner's box, the positions it holds and its visual line.
struct EditorLineItem {
  f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  i32 from = 0, to = 0;
  i32 base = 0;  // the position of its text element's first byte
  i32 next = -1;  // a text line: where the next line of its layout starts (to at a soft wrap, -1 after the last)
  ui::Element* el = nullptr;
  u32 line = 0;   // in its text element's layout
  u32 group = 0;  // the visual line, from the textblock's first
  bool chip = false;
};

// A line a caller of editor_line_items needs from a textblock without chips, where the others are
// not listed: the one showing pos with that affinity (by_y: the one nearest y in the owner's box),
// and with more 1 (-1) the line after (before) it too. Down from "li|ne 10" in a code block lists
// lines 10 and 11.
struct EditorLineWant {
  i32 pos = 0;
  bool upstream = false;
  bool by_y = false;
  f32 y = 0;
  i32 more = 0;
};

// A key press or release, typed text or a press of the pointer waiting for the layout.
struct EditorInput {
  u64 time = 0;
  platform::Key key = platform::Key::Unknown;
  u8 mods = 0;
  bool repeat = false;
  bool types = false;      // a key whose Text event follows
  bool text = false;       // typed text: EditorCore::ring_text[text_from, + text_len)
  bool press = false;      // a press of `button` with `clicks` at (x, y): x in the view's box, y in the list's content
  bool release = false;    // the key's release (KeyUp), behind its press
  bool prevented = false;  // the release came prevented (a handler before the view's)
  u8 clicks = 0;
  platform::MouseButton button = platform::MouseButton::None;
  u32 text_from = 0, text_len = 0;
  u32 serial = 0;  // the press's (EditorDrag::serial)
  f32 x = 0;
  f64 y = 0;
};

// A PageUp or PageDown waiting for the rows it scrolled to: the caret goes to (x, y), x in the
// view's box and y in the list's content.
struct EditorPage {
  bool active = false;
  bool extend = false;
  i8 dir = 0;
  u8 retries = 0;
  u64 time = 0;
  f64 y = 0;
  f32 x = 0;
};

// A press's drag (editor_pointer.h): the pointer it follows and the range the press selected,
// [from, to], that the drag keeps selected (a node press's node, else its word, textblock or
// position; -1 while the press waits in the ring).
struct EditorDrag {
  bool active = false;
  bool armed = false;    // the autoscroll timer runs
  bool pending = false;  // a move or a scroll waits for the layout
  u8 unit = 0;           // 0 positions, 1 words, 2 textblocks
  u8 retries = 0;
  u32 pointer = 0;
  u32 serial = 0;  // the latest press's: a press replayed from the ring sets the range when it is that one
  i32 node = -1;   // the pressed node's position, or -1
  i32 from = -1, to = -1;
  u64 doc_changes = 0;  // EditorCore::doc_changes when the range was set: another document ends the drag
  u64 time = 0;         // the latest move's (or autoscroll step's)
  V2 pos;               // the pointer, in window px
  ui::TimerId timer;
};

// What a press at a point hits (editor_pointer.h): the stop it gives and its affinity, the
// selectable chip or block atom under the point ([node, node_end], or -1), the position before the
// block holding the stop, and whether that block is a textblock. under and local are what the
// plugins' pointer_down hooks get (EditorPress::node_pos and local): the chip or leaf block under
// the point, selectable or not, and the point in its box, else in the textblock's.
struct EditorHit {
  i32 pos = -1;
  i32 node = -1, node_end = -1;
  i32 block = 0;
  i32 under = -1;
  V2 local{};
  bool upstream = false;
  bool text = false;
};

// A mark the placer found for an owner, before it groups the run's marks by owner.
struct EditorPlacing {
  u32 slot = kEditorNoSlot;
  u32 reserved = 0;
  EditorMark mark;
};

// A decoration hook the view collected (editor_hooks.h): its plugin, named in misuse reports, the
// runs it gave the textblock being rendered and the next of them a piece of its text reads.
struct EditorDecoration {
  const EditorDecorations* hook = nullptr;
  const model::Plugin* plugin = nullptr;
  Slice<const text::ColorRun> runs;
  Array<text::ColorRun> out;  // the hook's scratch (EditorDecorate::out)
  u32 next = 0;
  bool cache_reported = false, runs_reported = false;
};

// Frees the caches in [from, to) of caches (EditorCore::deco_caches) with their hooks' drop, each
// nulled first: an owner's caches when it unmounts, all of them when the hooks change.
inline void editor_drop_caches(Array<void*>& caches, const Array<EditorDecoration>& hooks, u32 from, u32 to) {
  const u32 n = hooks.len;
  for (u32 i = from; n && i < to && i < caches.len; ++i) {
    void* cache = caches[i];
    if (!cache) continue;
    caches[i] = nullptr;
    if (void (*drop)(void*) = hooks[i % n].hook->drop) drop(cache);
  }
}

struct EditorCore {
  model::ViewLike view;
  Array<u64> keys;  // a row key per top-level block, in document order
  u64 next_key = 1;  // row and nested block keys
  // The registry (editor_marks.h). Declared after view: slots release their nodes before the
  // state goes.
  Array<EditorBlockSlot> slots;
  Array<u32> free_slots;
  HashMap<u64, u32> slot_of_key;
  Array<u32> row_slots;  // the slots of mounted rows
  // The placer's last run: the marks of every marked block, and those blocks' slots (the blocks
  // showing mark components are listed too). The run lists the next ones in marked_next, then
  // swaps them in; it finds marks in placing first, then groups them by owner into marks.
  Array<EditorMark> marks;
  Array<u32> marked, marked_next;
  Array<EditorPlacing> placing;
  Array<Rect> sel_rects;  // a textblock's selection rects as the placer builds them
  Array<u32> code_slots;  // mounted textblock slots containing inline code or highlight marks
  Array<Rect> code_scratch;  // scratch rects while measuring inline-code pills
  Array<Rect> hl_scratch;    // scratch rects while measuring highlight fills
  u32 hover_link_slot = kEditorNoSlot;  // slot of the currently hovered link mark
  u32 hover_slot = kEditorNoSlot;       // slot of the currently hovered link or page-link chip
  i32 hover_link_from = -1, hover_link_to = -1;  // content offsets of the hovered link in its textblock
  i32 render_hover_from = -1, render_hover_to = -1;  // active hovered link range during editor_textblock
  EditorHover hover;
  Fn<void()> on_scroll;
  Fn<void()> on_hover_change;
  Fn<void(bool)> on_doc_change;
  Fn<void()> on_interaction_change;
  Fn<void()> on_placed;
  Fn<void(ui::Event&)> on_context_menu;
  Fn<bool(Str)> on_copy_code;
  String doc_dir;
  u32 doc_dir_rev = 0;
  Fn<void(Str)> on_open_attachment;
  Fn<void(Str)> on_reveal_attachment;
  // Drawn-mark buffers of owners that hold no marks: an owner drawing its first mark takes one, so
  // carets moving between blocks and rows scrolling in and out allocate nothing after warm-up.
  Array<Array<EditorMark>> spare_drawn;
  ui::StateHandle<u32> placer;  // the owning view's placer: runs after layout when ticked
  u64 placer_runs = 0;
  u64 place_visits = 0;  // nodes the placer's walks looked at (apart from map_visits)
  ui::VirtualListHandle layout;     // the owning view's list
  ui::StateHandle<u64> structure;   // the owning view's: bumped when blocks are inserted or removed
  ui::Ref<u8> owner;                // identifies the view showing the editor
  ui::StateHandle<u64> waiting;     // a second view waiting for the owner to unmount
  EditorPreedit preedit;
  EditorStats stats;
  // The caret. The owning view sets ui, root and the options; the placer puts the head's mark.
  ui::Ui* ui = nullptr;
  ui::Ref<EditorCore> self;
  ui::Ref<ui::Element*> root;  // the view's box
  ui::Ime ime;                 // the root's input method: a press commits its composition first
  f32 observed_width = 0;      // the root's width the placer last saw: another places the marks again
  ui::TimerId blink_timer;
  u64 blink_start = 0;  // the blink phase's start (ns): the latest change or focus
  f64 blink_ms = 0, blink_stop_ms = 0;
  f32 caret_width = 1;
  bool focused = false;
  bool caret_on = true;  // the blink phase shows the caret
  bool blink_armed = false;
  u32 head_slot = kEditorNoSlot;  // the slot showing the head and its caret rect (kind none on a range), or a gap's bar
  EditorMark head_mark;
  u32 ime_slot = kEditorNoSlot;  // while a preedit shows: the slot showing it and the caret rect at its caret
  EditorMark ime_mark;
  u64 changes = 0;         // state changes
  u64 placed_changes = 0;  // the changes the placer's last run saw
  u64 blink_changes = 0;   // the changes and preedit the blink phase started at
  u32 blink_preedit = 0;
  // Moves (editor_motion.h). The layout is current once the placer ran after the latest document
  // and preedit changes: doc_changes counts document changes, seen_* are the placer's at its render
  // and laid_* at its last run.
  u64 doc_changes = 0, seen_doc_changes = 0, laid_doc_changes = 0;
  u32 seen_preedit = 0, laid_preedit = 0;
  bool head_upstream = false;  // the head shows at the end of a visual line, not the next one's start
  bool pred_set = false, pred_upstream = false;  // a move's head and its affinity, adopted by dispatch
  i32 pred_pos = 0;
  bool goal_set = false, goal_next_set = false;  // Up and Down's x in the view's box, with the selection
  f32 goal_x = 0, goal_next_x = 0;               // it holds for (goal_next: a move's, adopted by dispatch)
  i32 goal_next_anchor = 0, goal_next_head = 0;
  EditorPage page;
  EditorDrag drag;
  Array<EditorLineItem> items;  // the visual lines of the textblock a move reads
  u32 item_lines = 0;  // that textblock's visual lines, the ones items leaves out included
  Array<EditorInput> ring;      // input waiting for the layout, from ring_next on
  String ring_text;
  u32 ring_next = 0;
  bool replaying = false;  // editor_replay runs (EditorReplayScope)
  // Per key, its presses in the ring from ring_next on: its release waits behind them
  // (editor_wait_key_up). Zero whenever the ring is empty (editor_ring_clear).
  u16 downs_waiting[(u32)platform::Key::Count] = {};
  u32 model_depth = 0, view_depth = 0;
  u64 model_start = 0, model_mark = 0;
  u64 event_time_ms = 0;  // the input event being handled (0: none)
  bool in_input = false;  // a key or text event is being handled
  ui::Site site;
  // The plugins' hooks (editor_hooks.h), in priority order: hooks_config's, without the edit-only
  // plugins' while hooks_read_only. hook_data is the collection's scratch.
  model::ConfigRef hooks_config;
  bool hooks_read_only = false;
  Array<const EditorMarksLook*> looks;
  Array<const EditorPointer*> pointers;
  Array<const void*> hook_data;
  // The decoration hooks, in priority order, and the caches they keep: a word per hook per registry
  // slot, deco_caches[slot * decorations.len + hook], grown when a slot's textblock first renders.
  Array<EditorDecoration> decorations;
  Array<void*> deco_caches;
  // Positions the changed hooks listed (deco_positions, scratch), and those whose owner had not
  // built the current node yet: the placer's next run renders their owners again unless they
  // rendered since the change deco_waiting_change counts.
  Array<i32> deco_positions, deco_waiting;
  u64 deco_waiting_change = 0;
  u64 deco_serial = 0;        // bumped when the hooks change (editor_collect_decorations)
  bool deco_runs = false;     // a hook gave runs to the textblock being rendered
  bool deco_styles = false;   // a hook has mark_style
  String seg_text;  // render scratch: the current segment
  Array<text::ColorRun> seg_runs;
  String label;
  String code_lang;    // render scratch: lowercased language header label
  String code_gutter;  // render scratch: line numbers for code block gutter
  // The placeholder (EditorPlaceholder), its text kept here for an accessible description too.
  // doc_empty: the document is one empty block of the schema's default type (editor_sync keeps it).
  String placeholder_text;
  Str (*placeholder_block)(const model::Node* textblock) = nullptr;
  Str (*placeholder_current_block)(const model::Node* textblock) = nullptr;
  bool placeholder_on = false, placeholder_current = false, doc_empty = false;
  bool modal_open = false;
  bool initialized = false;
  // Interactive table state: active column resize preview and contextual actions menu slot.
  struct TableResize {
    bool active = false;
    u32 table_slot = kEditorNoSlot;
    u32 col = 0;
    u32 pointer = 0;
    f32 start_x = 0;
    i32 start_w = 0;
    Array<i32> widths;
  } table_resize;
  u32 table_menu_slot = kEditorNoSlot;
  // Interactive image width resize preview (committed as one undoable set_node_markup on release).
  struct ImageResize {
    bool active = false;
    u32 slot = kEditorNoSlot;
    i8 side = 1;
    u32 pointer = 0;
    f32 start_x = 0;
    f32 start_w = 0;
    f32 current_w = 0;
    f32 max_w = 640.0f;
  } image_resize;

  EditorCore() = default;
  EditorCore(EditorCore&&) = default;
  // use_editor's component can unmount before the view, in the same commit: the core goes first
  // and its timers with it (the view's cleanup then finds no core). A view going first clears them
  // and nulls ui. The decoration caches go here unless the view's cleanup freed them first.
  ~EditorCore() {
    editor_drop_caches(deco_caches, decorations, 0, deco_caches.len);
    if (!ui) return;
    ui->clear_timer(blink_timer);
    if (drag.armed) ui->clear_timer(drag.timer);
  }
};

// Counts heap allocations of model work, minus the view's (see EditorViewScope).
struct EditorModelScope {
  EditorCore* c;
  explicit EditorModelScope(EditorCore* core) : c(core) {
    if (c->model_depth++ == 0) {
      c->model_start = heap_alloc_count();
      c->model_mark = 0;
    }
  }
  ~EditorModelScope() {
    if (--c->model_depth == 0) c->stats.model_allocs += heap_alloc_count() - c->model_start - c->model_mark;
  }
  EditorModelScope(const EditorModelScope&) = delete;
  EditorModelScope& operator=(const EditorModelScope&) = delete;
};

struct EditorViewScope {
  EditorCore* c;
  u64 start;
  explicit EditorViewScope(EditorCore* core) : c(core), start(core->view_depth++ == 0 ? heap_alloc_count() : 0) {}
  ~EditorViewScope() {
    if (--c->view_depth) return;
    const u64 d = heap_alloc_count() - start;
    c->stats.view_allocs += d;
    if (c->model_depth) c->model_mark += d;
  }
  EditorViewScope(const EditorViewScope&) = delete;
  EditorViewScope& operator=(const EditorViewScope&) = delete;
};

// Transactions dispatched while an input event is handled carry its time and count as input.
struct EditorEventScope {
  EditorCore* c;
  u64 saved;
  bool saved_input;
  EditorEventScope(EditorCore* core, u64 time_ns) : c(core), saved(core->event_time_ms), saved_input(core->in_input) {
    if (time_ns) c->event_time_ms = max<u64>(1, time_ns / 1000000);
    c->in_input = true;
  }
  ~EditorEventScope() {
    c->event_time_ms = saved;
    c->in_input = saved_input;
  }
  EditorEventScope(const EditorEventScope&) = delete;
  EditorEventScope& operator=(const EditorEventScope&) = delete;
};

inline bool editor_same(const ui::StateHandle<u32>& a, const ui::StateHandle<u32>& b) {
  return a.index == b.index && a.gen == b.gen;
}
inline bool editor_owns(const EditorCore* c, const ui::Ref<u8>& owner) {
  return c->owner.index == owner.index && c->owner.gen == owner.gen;
}
inline void editor_tick(const ui::StateHandle<u32>& tick) {
  if (tick.alive()) tick.update([](u32& v) { ++v; });
}
inline void editor_tick_key(EditorCore* c, u64 key) {
  if (const u32* s = c->slot_of_key.find(key)) editor_tick(c->slots[*s].tick);
}

// The registry and the placer (editor_marks.h, included at the end of this header).
inline u32 editor_register(EditorCore* c, u64 key, u32 parent, u32 index, const ui::StateHandle<u32>& tick,
                           const ui::Ref<ui::Element*>& element, const ui::Ref<ui::Element*>& text_element);
inline void editor_unregister(EditorCore* c, u64 key, const ui::StateHandle<u32>& tick);
inline void editor_free_slot(EditorCore* c, u32 s);
inline void editor_clear_slots(EditorCore* c);
// Slot s shows a block that paints its own background (opaque) or not: the counts above it follow.
inline void editor_set_opaque(EditorCore* c, u32 s, bool opaque);
inline void editor_set_has_code(EditorCore* c, u32 s, bool has_code);
inline i32 editor_slot_pos(const EditorCore* c, u32 slot);
inline u32 editor_block_owner(EditorCore* c, i32 pos);
inline void editor_table_resize_cancel(EditorCore* c);
inline void editor_set_table_menu(EditorCore* c, u32 table_slot, bool open);
inline void editor_tick_tables(EditorCore* c);
inline void editor_image_resize_cancel(EditorCore* c);
inline void editor_tick_media(EditorCore* c);
inline void editor_hover_move(EditorCore* c, ui::Event& e);
inline void editor_hover_clear(EditorCore* c);
inline bool editor_link_at_local(EditorCore* c, i32 pos, V2 local, i32* out_from, i32* out_to, String* out_href);
struct EditorPlacerProps {
  ui::Ref<EditorCore> core;
  f32 caret_width = 1;  // a change places the caret again
  u32 reserved = 0;
};
inline ui::Node* editor_placer(const EditorPlacerProps& p);
// The marks an owner draws (a component per caret or selection mark, a ring per frame): their count.
inline u32 editor_draw(EditorCore* c, u32 slot, const model::Node* block);
// The owner of slot b draws no marks: its buffer goes to the spares.
inline void editor_drop_drawn(EditorCore* c, EditorBlockSlot& b);
struct EditorMarkProps {
  ui::Ref<EditorCore> core;
  u32 slot = kEditorNoSlot;
  u16 index = 0;  // in the slot's drawn marks
  EditorMarkKind kind = EditorMarkKind::none;
  u8 reserved = 0;
  u32 look = 0;  // the mark's (EditorMark::look): another renders its classes again
};
inline ui::Node* editor_mark(const EditorMarkProps& p);
// The view gained or lost focus: the caret shows (blinking from now) or hides.
inline void editor_focus(EditorCore* c, bool focused);
// The caret rect of a cursor at pos in the textblock slot shows (content starting at start), and a
// rect in a block's box moved into the view's box (editor_marks.h).
inline bool editor_caret_rect(EditorCore* c, u32 slot, i32 start, i32 pos, bool upstream, EditorMark* out);
inline Rect editor_in_view(EditorCore* c, u32 slot, Rect r, bool outer = false);
inline Rect editor_clip_in_view(EditorCore* c, u32 slot, bool outer = false);
inline Rect editor_selection_bounds(EditorCore* c);
inline u32 editor_owner_at(EditorCore* c, i32 pos, i32* start);

inline void editor_notify_interaction(EditorCore* c) {
  if (c && c->on_interaction_change) {
    Fn<void()> fn = c->on_interaction_change;
    fn();
  }
}

inline void editor_notify_doc_change(EditorCore* c, bool replaced) {
  if (c && c->on_doc_change) {
    Fn<void(bool)> fn = c->on_doc_change;
    fn(replaced);
  }
}
// Moves that read the layout, and input waiting for it (editor_motion.h). The placer reads the
// visual lines of the textblocks a range covers in part through editor_line_items too.
inline bool editor_line_boundary(model::ViewLike* view, const model::EditorState& state, i32 pos, i32 dir, i32* out);
inline model::Selection editor_vertical_move(model::ViewLike* view, const model::EditorState& state,
                                             const model::Selection& sel, i32 dir, bool extend);
inline bool editor_wait_key(EditorCore* c, platform::Key key, u8 mods, bool repeat, u64 time_ns);
inline bool editor_wait_key_up(EditorCore* c, platform::Key key, u8 mods, bool prevented, u64 time_ns);
inline bool editor_wait_text(EditorCore* c, Str text, u64 time_ns);
inline void editor_ring_clear(EditorCore* c);
inline bool editor_page_start(EditorCore* c, i32 dir, bool extend, u64 time_ns);
inline void editor_motion_placed(EditorCore* c);
inline bool editor_line_items(EditorCore* c, u32 slot, i32 start, Slice<const EditorLineWant> want = {});
// Presses, drags and the position at a point (editor_pointer.h). A page move lands and a waiting
// press replays through editor_hit_content.
inline void editor_press(EditorCore* c, ui::Event& e);
inline void editor_drag_move(EditorCore* c, ui::Event& e);
inline void editor_drag_end(EditorCore* c);
inline void editor_drag_placed(EditorCore* c);
inline bool editor_hit_content(EditorCore* c, f64 y, f32 x, EditorHit* out);
inline void editor_press_replay(EditorCore* c, const EditorInput& in);
inline i32 editor_pos_at_point(EditorCore* c, V2 p);
inline bool editor_slot_composing(EditorCore* c, u32 slot);

// Text and hard breaks render as text ("\n" for a break); other inline nodes are chips.
inline bool editor_texty(const model::Node* n) { return n->is_text() || n->type->linebreak_replacement; }

// ---- Keys and rows follow the document

// How a fragment's children changed: [p, at) in place, then `removed` went and `inserted` came at
// `at`. O(log n) after a local edit: children compare by pointer and shared chunks are skipped.
struct EditorSplice {
  u32 p = 0, at = 0, removed = 0, inserted = 0;
};
inline EditorSplice editor_splice(const model::Fragment& fa, const model::Fragment& fb) {
  const u32 na = (u32)fa.child_count(), nb = (u32)fb.child_count();
  const u32 p = (u32)fa.shared_prefix(fb);
  const u32 s = (u32)fa.shared_suffix(fb, (i32)(min(na, nb) - p));
  const u32 ma = na - p - s, mb = nb - p - s, paired = min(ma, mb);
  return {p, p + paired, ma - paired, mb - paired};
}

// Keys follow the children: removed children's keys go, inserted children get new keys.
inline void editor_splice_keys(EditorCore* c, Array<u64>& keys, const EditorSplice& d) {
  if (d.removed) keys.remove_range(d.at, d.at + d.removed);
  if (!d.inserted) return;
  const u32 old = keys.len;
  keys.push_uninit(d.inserted);
  u64* k = keys.data;
  memmove(k + d.at + d.inserted, k + d.at, (usize)(old - d.at) * sizeof(u64));
  for (u32 i = 0; i < d.inserted; ++i) k[d.at + i] = c->next_key++;
}

// The document is one empty block of the schema's default type (a paragraph): O(1).
inline bool editor_doc_empty(const model::Node* doc) {
  if (doc->child_count() != 1) return false;
  const model::Node* b = doc->child(0);
  const model::ContentMatch* m = doc->type->content_match;
  return b->is_textblock() && b->content_size() == 0 && m && b->type == m->default_type();
}

// Keeps doc_empty: when it changes while the placeholder's text may show, the rows render again
// (the first block can stay the same node while blocks come and go after it).
inline void editor_track_empty(EditorCore* c, const model::Node* doc) {
  const bool empty = editor_doc_empty(doc);
  if (empty == c->doc_empty) return;
  c->doc_empty = empty;
  if (!c->placeholder_on || !c->placeholder_text.len()) return;
  for (u32 s : c->row_slots) editor_tick(c->slots[s].tick);
}

inline void editor_sync(EditorCore* c, const model::Node* a, const model::Node* b) {
  if (a == b) return;
  const model::Fragment& fa = a->content();
  const model::Fragment& fb = b->content();
  IW_ASSERT(c->keys.len == (u32)fa.child_count());
  const EditorSplice d = editor_splice(fa, fb);
  for (u32 i = 0; i < c->row_slots.len;) {
    const u32 s = c->row_slots[i];
    EditorBlockSlot& r = c->slots[s];
    if (!r.tick.alive()) {
      editor_free_slot(c, s);  // moves the last row slot to i
      continue;
    }
    if (r.index != kEditorNoRow && r.index >= d.p) {
      if (r.index < d.at) {
        if (fa.child((i32)r.index) != fb.child((i32)r.index)) editor_tick(r.tick);
      } else if (r.index < d.at + d.removed) {
        r.index = kEditorNoRow;
      } else {
        const u32 next = r.index + d.inserted - d.removed;
        if ((r.index == 0) != (next == 0)) editor_tick(r.tick);
        r.index = next;
      }
    }
    ++i;
  }
  editor_track_empty(c, b);
  if (!d.removed && !d.inserted) return;
  editor_splice_keys(c, c->keys, d);
  IW_ASSERT(c->keys.len == (u32)fb.child_count());
  if (c->layout.alive()) c->layout.splice(d.at, d.removed, d.inserted);
  if (c->structure.alive()) c->structure.update([](u64& v) { ++v; });
}

// A new document: every block gets a new key.
inline void editor_install(EditorCore* c, model::StateRef state) {
  const u32 old = c->keys.len, n = (u32)state->doc->child_count();
  c->keys.clear();
  u64* k = c->keys.push_uninit(n);
  for (u32 i = 0; i < n; ++i) k[i] = c->next_key++;
  for (u32 s : c->row_slots) c->slots[s].index = kEditorNoRow;
  c->view.state = move(state);
  c->doc_empty = editor_doc_empty(c->view.state->doc.get());
  ++c->changes;
  ++c->doc_changes;
  editor_hover_clear(c);
  c->head_upstream = c->goal_set = c->pred_set = c->goal_next_set = false;
  if (c->layout.alive()) c->layout.splice(0, old, n);
  if (c->structure.alive()) c->structure.update([](u64& v) { ++v; });
}

// Reports the hook extensions of config's plugins that give no hook (editor_hooks.h).
inline void editor_check_hooks(const model::Configuration* config, const ui::Site& site) {
  for (const model::PluginRef& p : config->plugins) {
    const Str name = p->spec.name;
    for (const model::PluginExtension& e : p->spec.extensions) {
      if (e.key == &kEditorMarksKey) {
        const EditorMarksLook* l = (const EditorMarksLook*)e.data;
        if (!l || (!l->caret_classes && !l->selection_classes && !l->frame_classes))
          editor_misuse(site, "give it caret_classes, selection_classes or frame_classes, or leave the extension out",
                        "plugin \"%.*s\" lists an EditorMarksLook without hooks", (int)name.len(), name.ptr);
      } else if (e.key == &kEditorPointerKey) {
        const EditorPointer* h = (const EditorPointer*)e.data;
        if (!h || !h->pointer_down)
          editor_misuse(site, "give it pointer_down, or leave the extension out",
                        "plugin \"%.*s\" lists an EditorPointer without pointer_down", (int)name.len(), name.ptr);
      } else if (e.key == &kEditorDecorationsKey) {
        const EditorDecorations* d = (const EditorDecorations*)e.data;
        if (!d || (!d->runs && !d->mark_style))
          editor_misuse(site, "give it runs or mark_style, or leave the extension out",
                        "plugin \"%.*s\" lists an EditorDecorations without runs or mark_style", (int)name.len(),
                        name.ptr);
      }
    }
  }
}

// The decoration hooks of config's plugins, without the edit-only plugins' when read_only, as
// Configuration::extensions lists them. The same hooks as before keep their caches (a state of the
// same plugins); other hooks drop every cache, forget the positions waiting for their owners and
// render every mounted owner again.
inline void editor_collect_decorations(EditorCore* c, const model::Configuration* config, bool read_only) {
  c->hook_data.clear();  // pairs: the hook, then its plugin
  for (const model::PluginRef& p : config->plugins) {
    bool only = false;
    if (read_only)
      for (const model::Plugin* e : config->edit_only) only = only || e == p.get();
    if (only) continue;
    for (const model::PluginExtension& e : p->spec.extensions) {
      const EditorDecorations* d = e.key == &kEditorDecorationsKey ? (const EditorDecorations*)e.data : nullptr;
      if (!d || (!d->runs && !d->mark_style)) continue;
      c->hook_data.push(d);
      c->hook_data.push(p.get());
    }
  }
  const u32 n = c->hook_data.len / 2;
  bool same = n == c->decorations.len;
  for (u32 i = 0; same && i < n; ++i) same = c->decorations[i].hook == c->hook_data[2 * i];
  if (same) {
    for (u32 i = 0; i < n; ++i) c->decorations[i].plugin = (const model::Plugin*)c->hook_data[2 * i + 1];
  } else {
    editor_drop_caches(c->deco_caches, c->decorations, 0, c->deco_caches.len);
    c->deco_caches.clear();
    c->decorations.clear();
    for (u32 i = 0; i < n; ++i) {
      EditorDecoration& d = c->decorations.emplace();
      d.hook = (const EditorDecorations*)c->hook_data[2 * i];
      d.plugin = (const model::Plugin*)c->hook_data[2 * i + 1];
    }
    ++c->deco_serial;
    c->deco_waiting.clear();
    for (const EditorBlockSlot& s : c->slots)
      if (s.live) editor_tick(s.tick);
  }
  c->hook_data.clear();
  c->deco_styles = false;
  for (const EditorDecoration& d : c->decorations) c->deco_styles = c->deco_styles || d.hook->mark_style;
}

// Collects the plugins' hooks again when the configuration or the view's editability changed since
// the last collection: true when marks may look otherwise now (the placer runs again).
inline bool editor_collect_hooks(EditorCore* c, const ui::Site& site) {
  const model::EditorState* s = c->view.state.get();
  if (!s) return false;
  const model::Configuration* config = s->config.get();
  const bool read_only = !c->view.editable;
  if (config == c->hooks_config.get() && read_only == c->hooks_read_only) return false;
  if (config != c->hooks_config.get()) {
    c->hooks_config = s->config;
    editor_check_hooks(config, site);
  }
  c->hooks_read_only = read_only;
  const bool had_looks = c->looks.len != 0;
  c->looks.clear();
  c->pointers.clear();
  c->hook_data.clear();
  config->extensions(&kEditorMarksKey, c->hook_data, read_only);
  for (const void* d : c->hook_data) {
    const EditorMarksLook* l = (const EditorMarksLook*)d;
    if (l && (l->caret_classes || l->selection_classes || l->frame_classes)) c->looks.push(l);
  }
  c->hook_data.clear();
  config->extensions(&kEditorPointerKey, c->hook_data, read_only);
  for (const void* d : c->hook_data) {
    const EditorPointer* h = (const EditorPointer*)d;
    if (h && h->pointer_down) c->pointers.push(h);
  }
  c->hook_data.clear();
  editor_collect_decorations(c, config, read_only);
  return had_looks || c->looks.len;
}

// The classes the plugins give a mark of this kind on node (editor_hooks.h): the first non-empty
// answer in priority order, else empty (the defaults). node is the frame's node or the selection's
// block.
inline Str editor_look(const EditorCore* c, EditorMarkKind kind, const model::Node* node) {
  const model::EditorState* s = c->view.state.get();
  if (!s) return Str();
  for (const EditorMarksLook* l : c->looks) {
    Str out;
    if (kind == EditorMarkKind::caret) {
      if (l->caret_classes) out = l->caret_classes(*s);
    } else if (!node) {
      return Str();
    } else if (kind == EditorMarkKind::frame) {
      if (l->frame_classes) out = l->frame_classes(*s, node);
    } else if (l->selection_classes) {
      out = l->selection_classes(*s, node);
    }
    if (!out.empty()) return out;
  }
  return Str();
}

// Mark m's look in block (EditorMark::look): a hash of its classes, 0 for the defaults.
inline u32 editor_mark_look(const EditorCore* c, const model::Node* block, const EditorMark& m) {
  if (!c->looks.len || !block) return 0;
  const model::Node* node = m.kind == EditorMarkKind::frame && m.at >= 0 ? block->node_at(m.at) : block;
  const Str classes = editor_look(c, m.kind, node);
  if (classes.empty()) return 0;
  const u32 h = (u32)hash_of(classes);
  return h ? h : 1;
}

// Scrolls the selection head's top-level block into view unless it shows already.
inline void editor_reveal(EditorCore* c) {
  const ui::VirtualListHandle& l = c->layout;
  if (!l.alive() || !c->view.state) return;
  const model::Node* doc = c->view.state->doc.get();
  const u32 n = (u32)doc->child_count();
  if (!n) return;
  const i32 head = c->view.state->selection.head();
  u32 index = n - 1;
  if (head <= 0) index = 0;
  else if (head < doc->content_size()) index = min((u32)doc->content().find_index(head).index, n - 1);
  const f64 top = l.row_offset(index), height = l.row_height(index);
  const f64 view_top = l.scroll_offset(), view_height = l.viewport_height();
  const bool shows = height <= view_height ? top >= view_top && top + height <= view_top + view_height
                                           : top < view_top + view_height && top + height > view_top;
  if (!shows) l.scroll_to_index(index);
}

// ---- Positions

// The segment and byte of position `local` from the start of a textblock's content: a walk of its
// inline nodes, each counted in *visits.
inline void editor_inline_point(const model::Node* block, i32 local, i32 bias, u32* segment, u32* byte, u64* visits) {
  u32 seg = 0, bytes = 0, at = 0;  // bytes: of the current segment, before the child
  bool done = false;
  block->for_each([&](const model::Node* child, i32 o, i32) {
    if (done) return;
    ++*visits;
    const i32 n = child->node_size();
    if (editor_texty(child)) {
      if (local > o + n) {
        bytes += (u32)n;
        return;
      }
      u32 b = (u32)(local - o);
      if (child->is_text()) {
        const Str t = child->text();
        if (bias > 0)
          while (b < t.len() && ((u8)t[b] & 0xC0) == 0x80) ++b;
        else
          while (b > 0 && b < t.len() && ((u8)t[b] & 0xC0) == 0x80) --b;
      }
      at = bytes + b;
      done = true;
      return;
    }
    if (local >= o + n) {
      ++seg;
      bytes = 0;
      return;
    }
    if (local > o && bias > 0) {  // inside an inline node with content: snap to an edge
      ++seg;
      bytes = 0;
    }
    at = bytes;
    done = true;
  });
  if (!done) at = bytes;
  *segment = seg;
  *byte = at;
}

// False at block boundaries. pos must be inside [0, content size]. Looks at the blocks on the way
// down (a binary search in each container) and the inline nodes of one textblock.
inline bool editor_point_at(EditorCore* c, i32 pos, i32 bias, EditorPoint* out) {
  const model::Fragment& top = c->view.state->doc->content();
  model::IndexOffset io = top.find_index(pos);
  if (io.offset == pos) return false;
  EditorPoint pt{(u32)io.index, 0, 0, 0};
  const model::Node* node = top.child(io.index);
  i32 local = pos - io.offset - 1;  // from the start of node's content
  ++c->stats.map_visits;
  while (!node->is_textblock()) {
    if (node->is_leaf()) return false;
    const model::Fragment& f = node->content();
    model::IndexOffset in = f.find_index(local);
    if (in.offset == local) return false;
    node = f.child(in.index);
    local -= in.offset + 1;
    pt.textblock += (u32)in.offset + 1;
    ++c->stats.map_visits;
  }
  editor_inline_point(node, local, bias, &pt.segment, &pt.byte, &c->stats.map_visits);
  *out = pt;
  return true;
}

struct EditorSegmentFind {
  u32 want = 0;  // the segment
  u32 byte = 0;
  i32 pos = -1;
  u32 len = 0;       // bytes of the wanted segment, when byte is past its end
  u32 segments = 0;  // the textblock's, when it has no segment `want`
  bool mid_char = false;
};

// The textblock whose content starts `rel` positions into top-level block `block`'s content, or
// null; *start is where its content starts in the document. A binary search in each container on
// the way down.
inline const model::Node* editor_textblock_at(EditorCore* c, u32 block, u32 rel, i32* start) {
  const model::Fragment& top = c->view.state->doc->content();
  const model::Node* node = top.child((i32)block);
  i32 at = top.offset_at((i32)block) + 1;
  i32 local = (i32)rel;  // from the start of node's content
  ++c->stats.map_visits;
  while (!node->is_textblock()) {
    if (node->is_leaf() || local <= 0 || local >= node->content_size()) return nullptr;
    const model::Fragment& f = node->content();
    const model::IndexOffset in = f.find_index(local);
    if (in.offset == local) return nullptr;
    at += in.offset + 1;
    local -= in.offset + 1;
    node = f.child(in.index);
    ++c->stats.map_visits;
  }
  if (local != 0) return nullptr;
  *start = at;
  return node;
}

// Looks for byte f.byte of segment f.want in a textblock whose content starts at `start`. False
// when it has fewer segments (f.segments says how many); else f.pos is set unless the byte is past
// the segment's end (then f.len says its length).
inline bool editor_find_segment(EditorCore* c, const model::Node* block, i32 start, EditorSegmentFind& f) {
  u32 segment = 0, len = 0;
  bool found = false;
  block->for_each([&](const model::Node* child, i32 o, i32) {
    if (found) return;
    ++c->stats.map_visits;
    const u32 n = (u32)child->node_size();
    if (editor_texty(child)) {
      if (segment == f.want && f.byte < len + n) {
        const u32 b = f.byte - len;
        f.mid_char = child->is_text() && ((u8)child->text()[b] & 0xC0) == 0x80;
        f.pos = start + o + (i32)b;
        found = true;
      }
      len += n;
      return;
    }
    if (segment == f.want) {
      if (f.byte == len) f.pos = start + o;
      f.len = len;
      found = true;
      return;
    }
    ++segment;
    len = 0;
  });
  if (found) return true;
  if (segment == f.want) {
    if (f.byte == len) f.pos = start + block->content_size();
    f.len = len;
    return true;
  }
  f.segments = segment + 1;
  return false;
}

// Whether [from, to) can show a preedit: inside one textblock, on character boundaries and not
// inside an inline node. Sets the top-level block, or why not.
inline bool editor_preedit_check(const model::Node* doc, i32 from, i32 to, u32* block, const char** why) {
  if (from < 0 || to < from || to > doc->content_size()) {
    *why = "is reversed or outside the document";
    return false;
  }
  const model::Fragment& top = doc->content();
  model::IndexOffset io = top.find_index(from);
  if (io.offset == from) {
    *why = "starts between blocks";
    return false;
  }
  *block = (u32)io.index;
  const model::Node* node = top.child(io.index);
  i32 start = io.offset + 1;  // where node's content starts
  while (!node->is_textblock()) {
    const model::IndexOffset in = node->is_leaf() ? model::IndexOffset{0, 0} : node->content().find_index(from - start);
    if (node->is_leaf() || in.offset == from - start) {
      *why = "starts between blocks";
      return false;
    }
    start += in.offset + 1;
    node = node->child(in.index);
  }
  if (to > start + node->content_size()) {
    *why = "ends outside the textblock it starts in";
    return false;
  }
  const i32 ends[2] = {from, to};
  for (i32 p : ends) {
    const i32 local = p - start;
    if (local >= node->content_size()) continue;
    model::IndexOffset in = node->content().find_index(local);
    if (in.offset == local) continue;
    const model::Node* child = node->child(in.index);
    if (!child->is_text()) {
      *why = "has an end inside an inline node";
      return false;
    }
    if (((u8)child->text()[local - in.offset] & 0xC0) == 0x80) {
      *why = "has an end inside a character";
      return false;
    }
  }
  return true;
}

// Moves the preedit through applied transactions; drops it when its range no longer fits.
inline void editor_map_preedit(EditorCore* c, const model::ApplyResult& r) {
  EditorPreedit& pe = c->preedit;
  ++pe.serial;
  i32 from = pe.from, to = pe.to;
  for (const model::Transaction* t : r.transactions) {
    from = t->mapping.map(from, 1);
    to = t->mapping.map(to, -1);
  }
  if (to < from) to = from;
  const u64 old_key = pe.key;
  u32 block = 0;
  const char* why = nullptr;
  if (editor_preedit_check(c->view.state->doc.get(), from, to, &block, &why)) {
    pe.from = from;
    pe.to = to;
    pe.key = c->keys[block];
  } else {
    pe.active = false;
    editor_drop_preedit_marks(pe);
  }
  editor_tick_key(c, old_key);
  if (pe.active && pe.key != old_key) editor_tick_key(c, pe.key);
}

// The composition's text and the input method's caret in it, kept while the preedit is hidden too
// (editor_motion_placed shows it again from them, passing pe.text itself).
inline void editor_preedit_text(EditorPreedit& pe, Str text, u32 caret) {
  pe.caret = min(caret, (u32)text.len());
  if (text.ptr == pe.text.str().ptr && text.len() == pe.text.len()) return;
  pe.text.clear();
  pe.text.append(text);
}

// Shows text over [from, to), which editor_preedit_check took (key: its row's), with the input
// method's caret `caret` bytes into it.
inline void editor_show_preedit(EditorCore* c, i32 from, i32 to, u64 key, Str text, u32 caret) {
  EditorViewScope scope(c);
  EditorPreedit& pe = c->preedit;
  if (pe.active && pe.key != key) editor_tick_key(c, pe.key);
  pe.active = true;
  pe.from = from;
  pe.to = to;
  pe.key = key;
  ++pe.serial;
  editor_preedit_text(pe, text, caret);
  if (c->hover_slot != kEditorNoSlot && c->hover_slot < c->slots.len) {
    i32 ps = 0;
    const u32 pslot = editor_owner_at(c, from, &ps);
    if (c->ime_slot == c->hover_slot || pslot == c->hover_slot || c->slots[c->hover_slot].key == key)
      editor_hover_clear(c);
  }
  editor_tick_key(c, pe.key);
  editor_tick(c->placer);
}

inline void editor_hide_preedit(EditorCore* c) {
  EditorPreedit& pe = c->preedit;
  if (!pe.active) return;
  pe.active = false;
  editor_drop_preedit_marks(pe);
  ++pe.serial;
  editor_tick_key(c, pe.key);
  editor_tick(c->placer);
}

// ---- Dispatch

// A state change: the head keeps the affinity a move predicted for it and the goal x goes with the
// selection the vertical move made; any other change of the selection or the document resets them.
inline void editor_adopt(EditorCore* c, const model::EditorState& old, const model::EditorState& now) {
  const bool same_doc = old.doc.get() == now.doc.get();
  if (!same_doc) {
    ++c->doc_changes;
    editor_hover_clear(c);
    if (c->table_resize.active) editor_table_resize_cancel(c);
    if (c->table_menu_slot != kEditorNoSlot) editor_set_table_menu(c, c->table_menu_slot, false);
    if (c->image_resize.active) editor_image_resize_cancel(c);
  }
  const bool same = same_doc && old.selection.eq(now.selection);
  const model::Selection& main = now.selection.main();
  if (c->pred_set && same_doc && main.head() == c->pred_pos) c->head_upstream = c->pred_upstream;
  else if (!same) c->head_upstream = false;
  if (c->goal_next_set && same_doc && main.anchor() == c->goal_next_anchor && main.head() == c->goal_next_head) {
    c->goal_set = true;
    c->goal_x = c->goal_next_x;
  } else if (!same) {
    c->goal_set = false;
  }
  c->pred_set = c->goal_next_set = false;
  if (!same_doc) editor_notify_doc_change(c, false);
}

// After a change of the state from before to after, the changed hooks list the blocks whose runs
// differ although the blocks did not change, and their owners render again. An owner that has not
// built the current node yet (the row of a list whose other item changed) waits for the placer's
// next run (editor_deco_resolve). Positions outside the document's content are left out.
inline void editor_deco_changed(EditorCore* c, const model::EditorState& before, const model::EditorState& after) {
  bool any = false;
  for (const EditorDecoration& d : c->decorations) any = any || d.hook->changed;
  if (!any) return;
  c->deco_positions.clear();
  for (const EditorDecoration& d : c->decorations)
    if (d.hook->changed) d.hook->changed(before, after, &c->deco_positions, d.hook->data);
  const i32 size = after.doc->content_size();
  for (const i32 pos : c->deco_positions) {
    if (pos <= 0 || pos >= size) continue;
    i32 start = 0;
    const u32 slot = editor_owner_at(c, pos, &start);
    if (slot != kEditorNoSlot) {
      editor_tick(c->slots[slot].tick);
    } else {
      c->deco_waiting.push(pos);
      c->deco_waiting_change = c->changes;
    }
  }
  c->deco_positions.clear();
}

// A dispatched change: the positions waiting for their owners move with its transactions, then
// the changed hooks run.
inline void editor_deco_dispatched(EditorCore* c, const model::ApplyResult& r, const model::EditorState& before) {
  if (c->deco_waiting.len && r.state->doc.get() != before.doc.get())
    for (i32& pos : c->deco_waiting)
      for (const model::Transaction* t : r.transactions) pos = t->mapping.map(pos, 1);
  editor_deco_changed(c, before, *r.state);
}

inline bool editor_dispatch(EditorCore* c, model::Transaction& tr, const ui::Site& site) {
  if (!c || !c->view.state) {
    editor_misuse(site, "create the editor with editor::use_editor and dispatch while it is mounted",
                  "dispatch on an editor without a state");
    return false;
  }
  const model::Node* before = tr.before();
  const model::Node* doc = c->view.state->doc.get();
  if (!before || (before != doc && !before->eq(doc))) {
    editor_misuse(site, "build it with ed.state()->tr() right before dispatching",
                  "dispatch got a transaction built from another state (%u steps)", (u32)tr.steps.len);
    return false;
  }
  if (c->event_time_ms) tr.time = c->event_time_ms;
  // Read-only: input may move the selection, not change the document, whatever plugin (a keymap
  // without edit_only, an input rule, an appended transaction) built the change.
  const bool read_only_input = c->in_input && !c->view.editable;
  if (read_only_input && tr.doc_changed()) {
    ++c->stats.refused;
    return false;
  }
  // Commands and hooks hold references into the old state while their dispatch replaces it.
  const model::StateRef keep = c->view.state;
  EditorModelScope model_scope(c);
  model::ApplyResult r = keep->apply_transaction(move(tr));
  if (!r.transactions.len) return false;
  if (read_only_input && r.state->doc.get() != keep->doc.get()) {
    ++c->stats.refused;
    return false;
  }
  c->view.state = r.state;
  ++c->changes;
  ++c->stats.transactions;
  editor_adopt(c, *keep, *r.state);
  {
    EditorViewScope view_scope(c);
    editor_sync(c, keep->doc.get(), r.state->doc.get());
    if (c->preedit.active) editor_map_preedit(c, r);
    if (r.state->scroll_to_selection != keep->scroll_to_selection) editor_reveal(c);
    editor_tick(c->placer);  // selection-only changes too: the marks follow the selection
    if (c->decorations.len) editor_deco_dispatched(c, r, *keep);
  }
  tr = move(*r.transactions[0]);
  return true;
}

inline void editor_view_dispatch(model::ViewLike* view, model::Transaction& tr) {
  EditorCore* c = view ? (EditorCore*)view->user : nullptr;
  editor_dispatch(c, tr, c ? c->site : ui::Site());
}

inline void editor_keep_focus(EditorCore* c) {
  if (!c || !c->ui || c->focused) return;
  ui::Document* doc = c->ui->document();
  ui::Element* root = c->root.get();
  if (doc && root) ui::focus(doc, root, false);
}

// Commits active IME composition FIRST, then resolves slot's post-commit position and verifies
// the target node still matches expected. Prevents stale offsets if IME commit shifts the doc.
inline bool editor_control_target(EditorCore* c, u32 slot, Str expected, model::StateRef* out_state, i32* out_pos,
                                  const model::Node** out_node) {
  if (!c || !c->view.state || !c->view.editable) return false;
  c->ime.commit();
  const model::StateRef keep = c->view.state;
  if (!keep) return false;
  const i32 pos = editor_slot_pos(c, slot);
  if (pos < 0 || pos >= keep->doc->content_size()) return false;
  const model::Node* node = keep->doc->node_at(pos);
  if (!node || node->type->name != expected) return false;
  *out_state = keep;
  *out_pos = pos;
  *out_node = node;
  return true;
}

// Dispatches an in-block UI control transaction as its own undoable event while keeping editor
// focus so Mod+Z works right after clicking the control.
inline bool editor_dispatch_control(EditorCore* c, model::Transaction& tr) {
  model::close_history(tr);
  const bool ran = editor_dispatch(c, tr, c->site);
  if (ran) editor_keep_focus(c);
  return ran;
}

// Runs a model command against an already-committed state from an in-block UI control.
inline bool editor_run_control_on(EditorCore* c, const model::EditorState& state, const model::Command& cmd) {
  const model::DispatchFn dispatch = [c](model::Transaction& tr) {
    model::close_history(tr);
    editor_dispatch(c, tr, c->site);
  };
  bool ran = false;
  {
    EditorModelScope scope(c);
    ran = model::run_command(cmd, state, &dispatch, &c->view);
  }
  if (ran) editor_keep_focus(c);
  return ran;
}

inline bool editor_toggle_open(EditorCore* c, u32 slot) {
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "toggle", &keep, &pos, &node)) return false;
  return editor_run_control_on(c, *keep, model::toggle_open(pos));
}

inline bool editor_toggle_task(EditorCore* c, u32 slot) {
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "task_item", &keep, &pos, &node)) return false;
  model::Transaction tr = keep->tr();
  if (!tr.set_node_attribute(pos, "checked", model::Value(!node->attr("checked").truthy()))) return false;
  return editor_dispatch_control(c, tr);
}

inline bool editor_cycle_callout(EditorCore* c, u32 slot) {
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "callout", &keep, &pos, &node)) return false;
  return editor_run_control_on(c, *keep, model::cycle_callout(pos, 1));
}

// Unwraps the exact callout at `slot` into its inner blocks, preserving and mapping the user's
// existing selection (including when nested inside or wrapping another callout).
inline bool editor_unwrap_callout(EditorCore* c, u32 slot) {
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "callout", &keep, &pos, &node)) return false;
  const model::Node* doc = keep->doc.get();
  const model::ResolvedPos r_open = model::resolve(doc, pos + 1);
  const model::ResolvedPos r_close = model::resolve(doc, pos + node->node_size() - 1);
  const model::NodeRange range{r_open, r_close, r_open.depth};
  i32 target = 0;
  if (!model::lift_target(range, &target)) return false;
  model::Transaction tr = keep->tr();
  if (!tr.lift(range, target)) return false;
  return editor_dispatch_control(c, tr);
}

// ---- Table controls (column widths, drag resize, + row/col, contextual actions menu)

constexpr i32 kTableMinColWidth = 48;
constexpr i32 kTableMaxColWidth = 1200;

// Extracts per-column stored colwidth values (0 = auto) from a table node via TableMap.
inline void editor_table_colwidths(const model::Node* table, Array<i32>& widths, bool* all_set) {
  widths.clear();
  if (all_set) *all_set = false;
  if (!table || table->type->name != "table") return;
  const model::TableMapRef map = model::table_map(table);
  if (!map || map->width <= 0) return;
  widths.resize((u32)map->width);
  for (u32 i = 0; i < widths.len; ++i) widths[i] = 0;
  i32 rpos = 0;
  for (i32 r = 0; r < table->child_count(); ++r) {
    const model::Node* row = table->child(r);
    i32 cpos = rpos + 1;
    for (i32 ci = 0; ci < row->child_count(); ++ci) {
      const model::Node* cell = row->child(ci);
      const model::Value& cw = cell->attr("colwidth");
      if (cw.kind == model::ValueKind::Array) {
        const Slice<const model::Value> items = cw.items();
        model::TableRect rect{};
        if (map->find_cell(cpos, &rect)) {
          const i32 span = rect.right - rect.left;
          if (span > 0 && (i32)items.len == span) {
            for (i32 k = 0; k < span; ++k) {
              const i32 w = items[(u32)k].int_or(0);
              if (w > 0 && rect.left + k < map->width && widths[(u32)(rect.left + k)] == 0)
                widths[(u32)(rect.left + k)] = clamp(w, kTableMinColWidth, kTableMaxColWidth);
            }
          }
        }
      }
      cpos += cell->node_size();
    }
    rpos += row->node_size();
  }
  bool every = widths.len > 0;
  for (i32 w : widths)
    if (w <= 0) every = false;
  if (all_set) *all_set = every;
}

inline void editor_tick_tables(EditorCore* c) {
  if (!c) return;
  for (u32 i = 0; i < c->slots.len; ++i) {
    const EditorBlockSlot& b = c->slots[i];
    if (b.live && b.shown.node && b.shown.node->type->name == "table") editor_tick(b.tick);
  }
}

inline u32 editor_table_find_ancestor_slot(const EditorCore* c, u32 slot) {
  u32 cur = slot;
  while (cur != kEditorNoSlot && cur < c->slots.len && c->slots[cur].live) {
    if (c->slots[cur].shown.node && c->slots[cur].shown.node->type->name == "table") return cur;
    cur = c->slots[cur].parent;
  }
  return kEditorNoSlot;
}

inline void editor_table_measure_widths(EditorCore* c, u32 table_slot, const model::TableMap* map, i32 table_pos,
                                        Array<i32>& widths) {
  widths.clear();
  if (!c || !map || map->width <= 0) return;
  widths.resize((u32)map->width);
  for (u32 i = 0; i < widths.len; ++i) widths[i] = 0;
  ui::Document* doc = c->ui ? c->ui->document() : nullptr;
  const EditorBlockSlot& tb = c->slots[table_slot];
  const model::Node* table = tb.shown.node.get();
  if (!table) return;
  // First pass: measure rendered single-column cells so drag starts at exact displayed width.
  if (doc && tb.shown.keys.len == (u32)table->child_count()) {
    i32 rpos = 0;
    for (i32 r = 0; r < table->child_count(); ++r) {
      const u32* rs = c->slot_of_key.find(tb.shown.keys[(u32)r]);
      const model::Node* row = table->child(r);
      if (rs && c->slots[*rs].live) {
        const EditorBlockSlot& rb = c->slots[*rs];
        if (rb.shown.keys.len == (u32)row->child_count()) {
          i32 cpos = rpos + 1;
          for (i32 ci = 0; ci < row->child_count(); ++ci) {
            const model::Node* cell = row->child(ci);
            model::TableRect rect{};
            if (map->find_cell(cpos, &rect) && rect.right - rect.left == 1 && rect.left >= 0 &&
                rect.left < map->width && widths[(u32)rect.left] == 0) {
              if (const u32* cs = c->slot_of_key.find(rb.shown.keys[(u32)ci]); cs && c->slots[*cs].live) {
                if (ui::Element* cel = c->slots[*cs].element.get()) {
                  const f32 w = ui::element_box(cel, doc).border.w();
                  if (w > 1.0f) widths[(u32)rect.left] = clamp((i32)lroundf(w), kTableMinColWidth, kTableMaxColWidth);
                }
              }
            }
            cpos += cell->node_size();
          }
        }
      }
      rpos += row->node_size();
    }
  }
  // Fallback for columns that only contain merged cells: stored colwidth, else proportional share.
  Array<i32> stored;
  editor_table_colwidths(table, stored, nullptr);
  for (u32 i = 0; i < widths.len; ++i) {
    if (widths[i] <= 0 && i < stored.len && stored[i] > 0) widths[i] = stored[i];
  }
  i32 fallback = 120;
  if (doc) {
    if (ui::Element* tel = tb.element.get()) {
      const f32 tw = ui::element_box(tel, doc).border.w();
      if (tw > 1.0f) fallback = clamp((i32)lroundf(tw / (f32)map->width), kTableMinColWidth, kTableMaxColWidth);
    }
  }
  (void)table_pos;
  for (u32 i = 0; i < widths.len; ++i)
    if (widths[i] <= 0) widths[i] = fallback;
}

inline void editor_table_resize_cancel(EditorCore* c) {
  if (!c || !c->table_resize.active) return;
  const u32 ts = c->table_resize.table_slot;
  const u32 pid = c->table_resize.pointer;
  c->table_resize = {};
  if (ui::Document* doc = c->ui ? c->ui->document() : nullptr) ui::release_pointer_capture(doc, pid);
  if (ts < c->slots.len && c->slots[ts].live) editor_tick(c->slots[ts].tick);
  editor_tick(c->placer);
  editor_notify_interaction(c);
}

inline void editor_table_resize_begin(EditorCore* c, u32 cell_slot, ui::Event& e) {
  if (!c || !c->view.state || !c->view.editable || c->view.composing || c->modal_open) return;
  if (e.button != platform::MouseButton::Left) return;
  const u32 table_slot = editor_table_find_ancestor_slot(c, cell_slot);
  if (table_slot == kEditorNoSlot) return;
  const i32 table_pos = editor_slot_pos(c, table_slot);
  const i32 cell_pos = editor_slot_pos(c, cell_slot);
  const model::Node* doc_node = c->view.state->doc.get();
  if (table_pos < 0 || table_pos >= doc_node->content_size()) return;
  const model::Node* table = doc_node->node_at(table_pos);
  if (!table || table->type->name != "table") return;
  if (cell_pos <= table_pos || cell_pos >= table_pos + table->node_size()) return;
  const model::TableMapRef map = model::table_map(table);
  if (!map || map->width <= 0) return;
  model::TableRect rect{};
  if (!map->find_cell(cell_pos - (table_pos + 1), &rect)) return;
  const i32 col = rect.right - 1;
  if (col < 0 || col >= map->width) return;
  if (c->table_menu_slot != kEditorNoSlot) editor_set_table_menu(c, c->table_menu_slot, false);
  Array<i32> widths;
  editor_table_measure_widths(c, table_slot, map.get(), table_pos, widths);
  if ((u32)col >= widths.len) return;
  c->table_resize.active = true;
  c->table_resize.table_slot = table_slot;
  c->table_resize.col = (u32)col;
  c->table_resize.pointer = e.pointer.id;
  c->table_resize.start_x = e.pos.x;
  c->table_resize.start_w = widths[(u32)col];
  c->table_resize.widths = move(widths);
  if (ui::Document* doc = c->ui ? c->ui->document() : nullptr)
    ui::set_pointer_capture(doc, e.current, e.pointer.id);
  editor_tick(c->slots[table_slot].tick);
  editor_keep_focus(c);
  editor_notify_interaction(c);
}

inline void editor_table_resize_move(EditorCore* c, ui::Event& e) {
  if (!c || !c->table_resize.active || e.pointer.id != c->table_resize.pointer) return;
  const u32 col = c->table_resize.col;
  if (col >= c->table_resize.widths.len) return;
  const i32 next_w = clamp((i32)lroundf((f32)c->table_resize.start_w + (e.pos.x - c->table_resize.start_x)),
                           kTableMinColWidth, kTableMaxColWidth);
  if (next_w == c->table_resize.widths[col]) return;
  c->table_resize.widths[col] = next_w;
  const u32 ts = c->table_resize.table_slot;
  if (ts < c->slots.len && c->slots[ts].live) editor_tick(c->slots[ts].tick);
  editor_tick(c->placer);
}

inline void editor_table_resize_end(EditorCore* c, ui::Event& e, bool commit) {
  if (!c || !c->table_resize.active || e.pointer.id != c->table_resize.pointer) return;
  const u32 ts = c->table_resize.table_slot;
  const u32 col = c->table_resize.col;
  const u32 pid = c->table_resize.pointer;
  const i32 start_w = c->table_resize.start_w;
  Array<i32> widths = move(c->table_resize.widths);
  c->table_resize = {};
  if (ui::Document* doc = c->ui ? c->ui->document() : nullptr) ui::release_pointer_capture(doc, pid);
  const bool changed = commit && col < widths.len && widths[col] != start_w;
  if (changed && !c->view.composing && !c->modal_open) {
    model::StateRef keep;
    i32 pos = -1;
    const model::Node* node = nullptr;
    if (editor_control_target(c, ts, "table", &keep, &pos, &node)) {
      const model::TableMapRef map = model::table_map(node);
      if (map && map->width == (i32)widths.len) {
        model::Transaction tr = keep->tr();
        model::set_column_widths(tr, pos + 1, widths.slice());
        editor_dispatch_control(c, tr);
        editor_notify_interaction(c);
        return;
      }
    }
  }
  if (ts < c->slots.len && c->slots[ts].live) editor_tick(c->slots[ts].tick);
  editor_tick(c->placer);
  editor_notify_interaction(c);
}

constexpr f32 kImageMinWidth = 48.0f;
constexpr f32 kImageMaxWidth = 1600.0f;

inline void editor_tick_media(EditorCore* c) {
  if (!c) return;
  for (u32 i = 0; i < c->slots.len; ++i) {
    const EditorBlockSlot& b = c->slots[i];
    if (!b.live || !b.shown.node) continue;
    const Str name = b.shown.node->type->name;
    if (name == "image" || name == "attachment") editor_tick(b.tick);
  }
}

inline void editor_image_resize_cancel(EditorCore* c) {
  if (!c || !c->image_resize.active) return;
  const u32 slot = c->image_resize.slot;
  const u32 pid = c->image_resize.pointer;
  c->image_resize = {};
  if (ui::Document* doc = c->ui ? c->ui->document() : nullptr) ui::release_pointer_capture(doc, pid);
  if (slot < c->slots.len && c->slots[slot].live) editor_tick(c->slots[slot].tick);
  editor_tick(c->placer);
  editor_notify_interaction(c);
}

inline void editor_image_resize_begin(EditorCore* c, u32 slot, i8 side, ui::Element* frame_el, ui::Element* block_el,
                                      ui::Event& e) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open || !c->ui || !c->view.state) return;
  if (e.button != platform::MouseButton::Left) return;
  if (slot >= c->slots.len || !c->slots[slot].live) return;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "image", &keep, &pos, &node)) return;
  if (c->table_resize.active) editor_table_resize_cancel(c);
  if (c->table_menu_slot != kEditorNoSlot) editor_set_table_menu(c, c->table_menu_slot, false);
  const f32 block_w = block_el ? (block_el->rect.x1 - block_el->rect.x0) : 640.0f;
  const f32 max_w = block_w >= kImageMinWidth ? clamp(block_w, kImageMinWidth, kImageMaxWidth) : kImageMaxWidth;
  const f32 stored_w = editor_app::media_parse_width_px(node->attr("width"));
  const f32 measured_w = frame_el ? (frame_el->rect.x1 - frame_el->rect.x0) : 0.0f;
  const f32 base_w = stored_w > 0.0f ? stored_w : (measured_w > 0.0f ? measured_w : 240.0f);
  const f32 start_w = clamp(base_w, kImageMinWidth, max_w);
  c->image_resize.active = true;
  c->image_resize.slot = slot;
  c->image_resize.side = side < 0 ? (i8)-1 : (i8)1;
  c->image_resize.pointer = e.pointer.id;
  c->image_resize.start_x = e.pos.x;
  c->image_resize.start_w = start_w;
  c->image_resize.current_w = start_w;
  c->image_resize.max_w = max_w;
  if (ui::Document* doc = c->ui->document(); doc && e.target) ui::set_pointer_capture(doc, e.target, e.pointer.id);
  e.prevent_default();
  e.stop_propagation();
  editor_tick(c->slots[slot].tick);
  editor_keep_focus(c);
  editor_notify_interaction(c);
}

inline void editor_image_resize_move(EditorCore* c, ui::Event& e) {
  if (!c || !c->image_resize.active || e.pointer.id != c->image_resize.pointer) return;
  const f32 delta = (e.pos.x - c->image_resize.start_x) * (f32)c->image_resize.side;
  const f32 next_w = floorf(clamp(c->image_resize.start_w + delta, kImageMinWidth, c->image_resize.max_w) + 0.5f);
  if (next_w == c->image_resize.current_w) return;
  c->image_resize.current_w = next_w;
  const u32 slot = c->image_resize.slot;
  if (slot < c->slots.len && c->slots[slot].live) editor_tick(c->slots[slot].tick);
  editor_tick(c->placer);
}

inline void editor_image_resize_end(EditorCore* c, ui::Event& e, bool commit) {
  if (!c || !c->image_resize.active || e.pointer.id != c->image_resize.pointer) return;
  const u32 slot = c->image_resize.slot;
  const u32 pid = c->image_resize.pointer;
  const f32 start_w = c->image_resize.start_w;
  const f32 current_w = c->image_resize.current_w;
  c->image_resize = {};
  if (ui::Document* doc = c->ui ? c->ui->document() : nullptr) ui::release_pointer_capture(doc, pid);
  const bool moved = commit && fabsf(current_w - start_w) >= 1.0f;
  if (moved && !c->view.composing && !c->modal_open) {
    model::StateRef keep;
    i32 pos = -1;
    const model::Node* node = nullptr;
    if (editor_control_target(c, slot, "image", &keep, &pos, &node)) {
      model::Transaction tr = keep->tr();
      tr.set_node_attribute(pos, "width", model::Value((i64)lroundf(current_w)));
      editor_dispatch_control(c, tr);
      editor_notify_interaction(c);
      return;
    }
  }
  if (slot < c->slots.len && c->slots[slot].live) editor_tick(c->slots[slot].tick);
  editor_tick(c->placer);
  editor_notify_interaction(c);
}

inline bool editor_image_set_align(EditorCore* c, u32 slot, Str align) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open) return false;
  if (align != "left" && align != "center" && align != "right") return false;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "image", &keep, &pos, &node)) return false;
  if (node->attr("align").str() == align) {
    editor_keep_focus(c);
    return true;
  }
  model::Transaction tr = keep->tr();
  tr.set_node_attribute(pos, "align", model::Value::string(align));
  return editor_dispatch_control(c, tr);
}

inline bool editor_image_commit_meta(EditorCore* c, u32 slot, Str alt, Str caption) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open) return false;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, slot, "image", &keep, &pos, &node)) return false;
  String clean_alt;
  editor_app::media_sanitize_inline(alt, clean_alt);
  String clean_cap;
  editor_app::media_sanitize_inline(caption, clean_cap);
  const Str old_alt = node->attr("alt").str();
  const model::Value& old_title = node->attr("title");
  const bool old_has_title = old_title.is_string();
  const Str old_cap = old_has_title ? old_title.str() : Str();
  const bool title_same = !clean_cap.len() ? !old_has_title : (old_has_title && old_cap == clean_cap.str());
  if (clean_alt.str() == old_alt && title_same) {
    editor_keep_focus(c);
    return true;
  }
  model::Transaction tr = keep->tr();
  tr.set_node_attribute(pos, "alt", model::Value::string(clean_alt.str()));
  // Empty caption must be stored as null so Markdown serialization succeeds cleanly.
  tr.set_node_attribute(pos, "title", !clean_cap.len() ? model::Value() : model::Value::string(clean_cap.str()));
  return editor_dispatch_control(c, tr);
}

inline bool editor_table_append_row(EditorCore* c, u32 table_slot) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open) return false;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, table_slot, "table", &keep, &pos, &node)) return false;
  const model::TableMapRef map = model::table_map(node);
  if (!map || map->height <= 0) return false;
  model::Transaction tr = keep->tr();
  model::add_row(tr, pos + 1, map->height);
  if (const model::Node* nt = tr.doc->node_at(pos); nt && nt->child_count() > 0) {
    const i32 row_pos = pos + 1 + nt->content().offset_at(nt->child_count() - 1);
    tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), row_pos + 2), 1));
    tr.scroll_into_view();
  }
  return editor_dispatch_control(c, tr);
}

inline bool editor_table_append_col(EditorCore* c, u32 table_slot) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open) return false;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* node = nullptr;
  if (!editor_control_target(c, table_slot, "table", &keep, &pos, &node)) return false;
  const model::TableMapRef map = model::table_map(node);
  if (!map || map->width <= 0) return false;
  model::Transaction tr = keep->tr();
  model::add_column(tr, pos + 1, map->width);
  if (const model::Node* nt = tr.doc->node_at(pos); nt && nt->child_count() > 0) {
    const model::TableMapRef nmap = model::table_map(nt);
    if (nmap && nmap->width > 0 && nmap->height > 0 && nmap->map.len >= (u32)nmap->width) {
      const i32 cell_off = nmap->map[(u32)(nmap->width - 1)];
      if (cell_off >= 0) {
        tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), pos + 1 + cell_off + 1), 1));
        tr.scroll_into_view();
      }
    }
  }
  return editor_dispatch_control(c, tr);
}

inline bool editor_selection_in_table_at(const model::EditorState& state, i32 table_pos, const model::Node* table) {
  model::ResolvedPos cell;
  if (!model::selection_cell(state, &cell)) return false;
  return cell.pos > table_pos && cell.pos < table_pos + table->node_size();
}

inline void editor_set_table_menu(EditorCore* c, u32 table_slot, bool open) {
  if (!c) return;
  if (!open) {
    if (c->table_menu_slot == table_slot) {
      c->table_menu_slot = kEditorNoSlot;
      if (table_slot < c->slots.len && c->slots[table_slot].live) editor_tick(c->slots[table_slot].tick);
    }
    return;
  }
  if (!c->view.state || !c->view.editable || c->view.composing || c->modal_open) return;
  if (table_slot >= c->slots.len || !c->slots[table_slot].live) return;
  const i32 pos = editor_slot_pos(c, table_slot);
  const model::Node* doc = c->view.state->doc.get();
  if (pos < 0 || pos >= doc->content_size()) return;
  const model::Node* table = doc->node_at(pos);
  if (!table || table->type->name != "table") return;
  if (!editor_selection_in_table_at(*c->view.state, pos, table)) {
    model::Transaction tr = c->view.state->tr();
    tr.set_selection(model::selection_near(model::resolve(doc, pos + 2), 1));
    editor_dispatch(c, tr, c->site);
  }
  const u32 prev = c->table_menu_slot;
  c->table_menu_slot = table_slot;
  if (prev != kEditorNoSlot && prev != table_slot && prev < c->slots.len && c->slots[prev].live)
    editor_tick(c->slots[prev].tick);
  editor_tick(c->slots[table_slot].tick);
}

inline bool editor_open_table_menu_at_selection(EditorCore* c) {
  if (!c || !c->view.state || !c->view.editable || c->view.composing || c->modal_open) return false;
  const model::Node* doc = c->view.state->doc.get();
  const model::ResolvedPos r = model::resolve(doc, c->view.state->selection.main().anchor());
  for (i32 d = r.depth; d >= 1; --d) {
    if (r.node(d)->type->name == "table") {
      const i32 table_pos = r.before(d);
      const u32 slot = editor_block_owner(c, table_pos);
      if (slot == kEditorNoSlot) return false;
      editor_set_table_menu(c, slot, true);
      return true;
    }
  }
  return false;
}

enum class EditorTableAction : u8 {
  AddRowBefore,
  AddRowAfter,
  DeleteRow,
  AddColBefore,
  AddColAfter,
  DeleteCol,
  ToggleHeaderRow,
  ToggleHeaderCol,
  MergeCells,
  SplitCell,
  DeleteTable,
};

inline model::Command editor_table_action_cmd(EditorTableAction action) {
  switch (action) {
    case EditorTableAction::AddRowBefore: return model::add_row_before();
    case EditorTableAction::AddRowAfter: return model::add_row_after();
    case EditorTableAction::DeleteRow: return model::delete_row();
    case EditorTableAction::AddColBefore: return model::add_column_before();
    case EditorTableAction::AddColAfter: return model::add_column_after();
    case EditorTableAction::DeleteCol: return model::delete_column();
    case EditorTableAction::ToggleHeaderRow: return model::toggle_header_row();
    case EditorTableAction::ToggleHeaderCol: return model::toggle_header_column();
    case EditorTableAction::MergeCells: return model::merge_cells();
    case EditorTableAction::SplitCell: return model::split_cell();
    case EditorTableAction::DeleteTable: return model::delete_table();
  }
  return model::delete_table();
}

inline bool editor_table_menu_run(EditorCore* c, u32 table_slot, EditorTableAction action) {
  if (!c || !c->view.editable || c->view.composing || c->modal_open) return false;
  editor_set_table_menu(c, table_slot, false);
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* table = nullptr;
  if (!editor_control_target(c, table_slot, "table", &keep, &pos, &table)) return false;
  if (!editor_selection_in_table_at(*keep, pos, table)) {
    model::Transaction tr = keep->tr();
    tr.set_selection(model::selection_near(model::resolve(keep->doc.get(), pos + 2), 1));
    editor_dispatch(c, tr, c->site);
    keep = c->view.state;
    if (!keep) return false;
  }
  return editor_run_control_on(c, *keep, editor_table_action_cmd(action));
}

// A key press: the plugins' handle_key_down hooks in priority order, then the view's own keys
// (PageUp and PageDown). 1: handled; 2: a space that types (the Text event follows); 0: neither.
inline u32 editor_key(EditorCore* c, platform::Key key, u8 mods, u64 time_ns) {
  EditorEventScope time(c, time_ns);
  c->pred_set = c->goal_next_set = false;
  const model::StateRef keep = c->view.state;
  bool handled = false;
  {
    EditorModelScope scope(c);
    handled = model::dispatch_key_down(c->view, {.key = key, .mods = mods, .composing = c->view.composing});
  }
  if (!handled && (key == platform::Key::PageUp || key == platform::Key::PageDown) && !(mods & ~platform::ModShift))
    handled = editor_page_start(c, key == platform::Key::PageDown ? 1 : -1, mods != 0, time_ns);
  if (handled) return 1;
  if (c->view.editable && key == platform::Key::Space && !(mods & (platform::ModCtrl | platform::ModAlt | platform::ModSuper)))
    return 2;
  return 0;
}

// Typed text: the handle_text_input hooks (input rules), else it replaces the selection.
inline void editor_text_input(EditorCore* c, Str text, u64 time_ns) {
  EditorEventScope time(c, time_ns);
  c->pred_set = c->goal_next_set = false;
  const model::StateRef keep = c->view.state;
  EditorModelScope scope(c);
  if (!model::dispatch_text_input(c->view, keep->selection.from(), keep->selection.to(), text) && c->view.editable) {
    model::Transaction tr = keep->tr();
    tr.insert_text(text);
    tr.set_meta_ptr(&model::kMetaUiEvent, "input");
    tr.scroll_into_view();
    editor_dispatch(c, tr, c->site);
  }
}

// Whether a key press may type (the platform sends a Text event after it): a character key
// without Super, and without Ctrl unless Alt is down too (AltGr). Alt alone types on macOS.
inline bool editor_key_types(platform::Key key, u8 mods) {
  using platform::Key;
  if ((mods & platform::ModSuper) || ((mods & platform::ModCtrl) && !(mods & platform::ModAlt))) return false;
  return (key >= Key::A && key <= Key::Num9) || key == Key::Space || (key >= Key::Minus && key <= Key::KpAdd);
}

// A key waiting for the layout counts as handled, as a text area's navigation keys do: the page
// hears it when it replays, if the view leaves it then (editor_replay_unhandled). One that types
// lets its Text event come, which waits behind it.
inline void editor_key_down(ui::Ref<EditorCore> core, ui::Event& e) {
  EditorCore* c = core.ptr();
  if (!c || !c->view.state || e.prevented) return;
  if (e.target && e.target != c->root.get() && e.target != c->layout.scroller()) return;
  if (c->table_resize.active && e.key == platform::Key::Escape) {
    editor_table_resize_cancel(c);
    e.prevent_default();
    e.stop_propagation();
    return;
  }
  if (c->image_resize.active && e.key == platform::Key::Escape) {
    editor_image_resize_cancel(c);
    e.prevent_default();
    e.stop_propagation();
    return;
  }
  constexpr u8 kMod = model::kMacKeys ? platform::ModSuper : platform::ModCtrl;
  const bool want_table_menu =
      (e.key == platform::Key::Menu && e.mods == 0) ||
      (e.key == platform::Key::F10 && e.mods == platform::ModShift) ||
      (e.key == platform::Key::T && e.mods == (u8)(kMod | platform::ModShift));
  if (want_table_menu && editor_open_table_menu_at_selection(c)) {
    e.prevent_default();
    e.stop_propagation();
    return;
  }
  u32 r = 0;
  if (editor_wait_key(c, e.key, e.mods, e.repeat, e.time)) r = editor_key_types(e.key, e.mods) ? 2 : 1;
  else r = editor_key(c, e.key, e.mods, e.time);
  if (r == 1) {
    e.prevent_default();
    e.stop_propagation();
  } else if (r == 2) {
    // Text: keep the list from scrolling a page on a space, the Text event follows.
    e.stop_propagation();
  }
}

// A key's release while its press waits waits behind it (editor_wait_key_up), held as the press
// is: the page hears Space up after the replayed Space down, and the release clicks the button
// the replayed Space pressed. A release whose press did not wait goes on live.
inline void editor_key_up(ui::Ref<EditorCore> core, ui::Event& e) {
  EditorCore* c = core.ptr();
  if (!c) return;
  if (e.target && e.target != c->root.get() && e.target != c->layout.scroller()) return;
  if (!editor_wait_key_up(c, e.key, e.mods, e.prevented, e.time)) return;
  e.prevent_default();
  e.stop_propagation();
}

inline void editor_text(ui::Ref<EditorCore> core, ui::Event& e) {
  EditorCore* c = core.ptr();
  if (!c || !c->view.state || e.prevented || e.text.empty()) return;
  if (e.target && e.target != c->root.get() && e.target != c->layout.scroller()) return;
  if (e.text.len() == 1 && ((u8)e.text[0] < 0x20 || (u8)e.text[0] == 0x7F)) return;
  if (!editor_wait_text(c, e.text, e.time)) editor_text_input(c, e.text, e.time);
  e.prevent_default();
  e.stop_propagation();
}

// ---- Input methods (use_ime on the view's root)

// Where the composition's preedit shows: over the main selection when it lies in one textblock,
// else at its start; false on a gap cursor or a block's node selection. In "Ask @Dana about it",
// composing over "about" (7 to 12) shows the preedit in its place; over a range from 7 into the
// next paragraph, at 7.
inline bool editor_compose_range(EditorCore* c, i32* from, i32* to, u64* key) {
  const model::Node* doc = c->view.state->doc.get();
  const model::Selection& sel = c->view.state->selection;
  u32 block = 0;
  const char* why = nullptr;
  *from = sel.from();
  *to = sel.to();
  if (!editor_preedit_check(doc, *from, *to, &block, &why)) {
    *to = *from;
    if (!editor_preedit_check(doc, *from, *to, &block, &why)) return false;
  }
  *key = c->keys[block];
  return true;
}

// A composition starts (text empty) or its preedit changes: the preedit shows over the selection,
// its caret where the input method puts it, and the keymap and input rules leave the keys to the
// input method (view.composing). Composing "ka" after "Ask " shows "Ask ka", the caret after "ka".
inline void editor_compose(EditorCore* c, Str text, u32 caret) {
  const bool starting = !c->view.composing;
  c->view.composing = true;
  if (starting) {
    if (c->table_resize.active) editor_table_resize_cancel(c);
    if (c->table_menu_slot != kEditorNoSlot) editor_set_table_menu(c, c->table_menu_slot, false);
    if (c->image_resize.active) editor_image_resize_cancel(c);
    editor_tick_tables(c);
    editor_tick_media(c);
    if (c->head_slot < c->slots.len && c->slots[c->head_slot].live) editor_tick(c->slots[c->head_slot].tick);
    if (c->doc_empty && c->keys.len > 0) editor_tick_key(c, c->keys[0]);
    editor_notify_interaction(c);
  }
  i32 from = 0, to = 0;
  u64 key = 0;
  if (c->view.state && editor_compose_range(c, &from, &to, &key)) {
    editor_show_preedit(c, from, to, key, text, caret);
  } else {
    editor_hide_preedit(c);
    editor_preedit_text(c->preedit, text, caret);
  }
}

// The composition ends: the preedit goes, and committed text goes in as typed text does (input
// rules, else it replaces the selection in one transaction), behind input waiting for the layout.
// A cancel commits nothing.
inline void editor_compose_end(EditorCore* c, Str committed) {
  if (c->view.composing) {
    c->view.composing = false;
    editor_hide_preedit(c);
    editor_tick_tables(c);
    editor_tick_media(c);
    if (c->head_slot < c->slots.len && c->slots[c->head_slot].live) editor_tick(c->slots[c->head_slot].tick);
    if (c->doc_empty && c->keys.len > 0) editor_tick_key(c, c->keys[0]);
    editor_notify_interaction(c);
  }
  if (!committed.len() || !c->view.state) return;
  const u64 time = c->ui ? c->ui->now() : 0;
  if (!editor_wait_text(c, committed, time)) editor_text_input(c, committed, time);
}

// ---- Rendering

// Mark colors from the palette rows of the document a block renders in (Document::palette, which
// Theme::set_row picks): under Blue a link draws #2563EB light and #60A5FA dark, under Inkwell
// #176557 and #93D9BF.
struct EditorPalette {
  bool ready = false;
  u16 rows[2] = {0, 1};  // the light and dark rows the colors come from
  u32 uses = 0;          // editor_palette() calls: a block that made one follows the rows
  Color light[5], dark[5];
};
inline EditorPalette g_editor_palette;
// The palette's slots: link, highlight, preedit, inline code, and strike. Other marks draw in the
// text's color (editor_mark_style).
constexpr u32 kEditorInkLink = 0, kEditorInkHighlight = 1, kEditorInkPreedit = 2, kEditorInkCode = 3,
              kEditorInkStrike = 4, kEditorNoInk = 0xFFFFFFFF;

// Points the palette at the rows light and dark; the colors are looked up again only when they
// change. Links and inline code take primary-text, the primary hue that reaches 4.5:1 as text
// (ui/theme.h): Blue dark's primary #2563EB is a fill, its primary-text #60A5FA. Strike takes
// muted-foreground, highlight takes chart-5, and the preedit takes ring. A row the table lacks
// (ui::kNoPalette) gives Inkwell's colors.
inline void editor_palette_rows(u16 light, u16 dark) {
  EditorPalette& p = g_editor_palette;
  if (p.ready && p.rows[0] == light && p.rows[1] == dark) return;
  struct Slot {
    const char* token;
    u32 light, dark;
  };
  static constexpr Slot kSlots[] = {
      {"primary-text", 0x176557, 0x93D9BF},
      {"chart-5", 0x984E62, 0xF1A8B3},
      {"ring", 0x8E5315, 0xF0B879},
      {"primary-text", 0x176557, 0x93D9BF},
      {"muted-foreground", 0x71717A, 0xA1A1AA},
  };
  static_assert(IW_COUNT(kSlots) == IW_COUNT(p.light), "a token for each palette slot");
  const Slice<const char* const> columns = ui::theme_palette_tokens();
  const Slice<const u32> lights = ui::theme_palette(light), darks = ui::theme_palette(dark);
  for (u32 i = 0; i < IW_COUNT(kSlots); ++i) {
    u32 column = 0;
    while (column < columns.len && cstr(columns[column]) != cstr(kSlots[i].token)) ++column;
    p.light[i] = rgb(column < lights.len ? lights[column] : kSlots[i].light);
    p.dark[i] = rgb(column < darks.len ? darks[column] : kSlots[i].dark);
  }
  p.rows[0] = light;
  p.rows[1] = dark;
  p.ready = true;
}

// The colors of the rows a block last rendered with (Inkwell's before any did). Each call counts
// in uses: the block that drew a color with it renders again when the rows change
// (editor_palette_watch).
inline const EditorPalette& editor_palette() {
  EditorPalette& p = g_editor_palette;
  if (!p.ready) editor_palette_rows(0, 1);
  ++p.uses;
  return p;
}

// The view's document rows, light | dark << 16 (editor_view_component), read by the blocks that
// drew a palette color: a theme change renders those blocks again, and no other.
inline const ui::Context<u32> kEditorPaletteRows{0x00010000};
// Provided nowhere. A block that drew no palette color reads it instead, which unlinks it from the
// rows: a context hook that a render skips stays linked.
inline const ui::Context<u32> kEditorNoPaletteRows{0};

// Before a block renders: the palette takes the rows of ui's document. Returns the use count for
// editor_palette_watch.
inline u32 editor_palette_follow() {
  const ui::Document* d = ui::document();
  editor_palette_rows(d ? d->palette[0] : 0, d ? d->palette[1] : 1);
  return g_editor_palette.uses;
}

// After the block rendered: links its component to the rows when it read the palette since
// editor_palette_follow returned uses. One call per render of the component.
inline void editor_palette_watch(u32 uses) {
  (void)ui::use_context(g_editor_palette.uses != uses ? kEditorPaletteRows : kEditorNoPaletteRows);
}

// Sets a mark's fields in run: strong SemiBold (600) unless the textblock is already at least 600
// (so H1/H2 stay 700 and H3-H6/th/toggle_summary stay 600), em in the true italic face (with
// synthetic oblique fallback), code in mono primary-text (weight 500 in 400 body, inheriting
// higher heading/header weights), sub and superscript off the baseline, underline as a line,
// strike in muted-foreground, link in primary-text underlined at rest (weight 500 in 400 body,
// inheriting higher heading/header weights), and highlight recognized as view-styled (painted via
// background fill rects behind text).
inline bool editor_mark_style(const model::MarkType* type, text::ColorRun* run, u32* ink, u16 base_weight = 400) {
  const Str name = type->name;
  if (type->code || name == "code") {
    run->family = text::RunFamily::Mono;
    if (!run->weight && base_weight < 500) run->weight = 500;
    *ink = min(*ink, kEditorInkCode);
  } else if (name == "strong") {
    if (base_weight < 600) run->weight = 600;
  } else if (name == "em") run->italic = 1;
  else if (name == "underline") run->underline = 1;
  else if (name == "strike") {
    run->strike = 1;
    *ink = min(*ink, kEditorInkStrike);
  } else if (name == "subscript") run->position = text::RunPosition::Sub;
  else if (name == "superscript") run->position = text::RunPosition::Super;
  else if (name == "link") {
    run->underline = 1;
    if (!run->weight && base_weight < 500) run->weight = 500;
    *ink = min(*ink, kEditorInkLink);
  } else if (name == "highlight") return true;
  else return false;
  return true;
}

inline bool editor_has_mark_named(const model::MarkSet* marks, Str name) {
  for (u32 i = 0; i < model::set_count(marks); ++i)
    if ((*marks)[i]->type->name == name) return true;
  return false;
}

inline bool editor_has_code_mark(const model::MarkSet* marks) {
  for (u32 i = 0; i < model::set_count(marks); ++i) {
    const model::MarkType* t = (*marks)[i]->type;
    if (t->code || t->name == "code") return true;
  }
  return false;
}

inline bool editor_hover_link_hit(const EditorCore* c, const model::MarkSet* marks, u32 at, u32 len) {
  return c->render_hover_from < c->render_hover_to && (i32)at < c->render_hover_to &&
         (i32)(at + len) > c->render_hover_from && editor_has_mark_named(marks, "link");
}

inline bool editor_same_style(const text::ColorRun& a, const text::ColorRun& b) {
  return a.light == b.light && a.dark == b.dark && a.oblique == b.oblique && a.underline == b.underline && a.strike == b.strike &&
         a.italic == b.italic && a.position == b.position && a.family == b.family && a.weight == b.weight;
}

// Appends run, or extends the last run when it ends where run starts with the same style.
inline void editor_push_run(EditorCore* c, const text::ColorRun& run) {
  if (run.from >= run.to) return;
  if (c->seg_runs.len) {
    text::ColorRun& last = c->seg_runs.last();
    if (last.to == run.from && editor_same_style(last, run)) {
      last.to = run.to;
      return;
    }
  }
  c->seg_runs.push(run);
}

// One run for a text node, whatever its marks: a highlight's or a link's color joins the fields of
// the other marks there, so the runs never overlap. Text without marks appends its bytes and no run.
inline void editor_append(EditorCore* c, Str text, const model::MarkSet* marks, bool hover_link = false,
                          u16 base_weight = 400) {
  const u32 from = (u32)c->seg_text.len();
  c->seg_text.append(text);
  if (!model::set_count(marks)) return;
  text::ColorRun run = {.from = from, .to = (u32)c->seg_text.len()};
  u32 ink = kEditorNoInk;
  bool styled = false;
  for (u32 i = 0; i < model::set_count(marks); ++i)
    styled |= editor_mark_style((*marks)[i]->type, &run, &ink, base_weight);
  if (hover_link) {
    run.underline = 1;
    styled = true;
  }
  if (!styled) return;
  if (ink != kEditorNoInk) {
    const EditorPalette& pal = editor_palette();
    run.light = pal.light[ink];
    run.dark = pal.dark[ink];
  }
  if (!text::detail::run_font(run) && !text::detail::run_paints(run)) return;
  editor_push_run(c, run);
}

// The marks the preedit's text takes once committed over [from, to): the stored marks its textblock
// allows, else model::insert_marks. XY composed after "bo" in "a **bold** c" takes strong; a strong
// stored in a code block, which allows no marks, gives none. The insert_marks branch needs no
// filter: its marks come from text in the same textblock.
inline model::MarkSetRef editor_preedit_marks(const EditorCore* c) {
  const model::EditorState* st = c->view.state.get();
  const model::Node* doc = st->doc.get();
  const model::ResolvedPos from = model::resolve(doc, c->preedit.from);
  if (st->has_stored_marks) return from.parent()->type->allowed_marks(st->stored_marks.get());
  if (c->preedit.to == c->preedit.from) return model::insert_marks(from, from);
  return model::insert_marks(from, model::resolve(doc, c->preedit.to));
}

// The preedit with the fields its marks set (editor_preedit_marks), in the preedit's color in place
// of a link's or a highlight's: a composition inside a link reads "ink 2 underline".
inline void editor_append_preedit(EditorCore* c, const model::MarkSet* marks, u16 base_weight = 400) {
  const u32 from = (u32)c->seg_text.len();
  c->seg_text.append(c->preedit.text.str());
  text::ColorRun run = {.from = from, .to = (u32)c->seg_text.len()};
  u32 ink = kEditorNoInk;
  for (u32 i = 0; i < model::set_count(marks); ++i) editor_mark_style((*marks)[i]->type, &run, &ink, base_weight);
  const EditorPalette& pal = editor_palette();
  run.light = pal.light[kEditorInkPreedit];
  run.dark = pal.dark[kEditorInkPreedit];
  editor_push_run(c, run);
}

// ---- Decorations (editor_hooks.h)

// The view styles the mark itself (editor_mark_style): strong, em, code, sub and superscript,
// underline, strike, a link and a highlight.
inline bool editor_view_styles(const model::MarkType* type) {
  text::ColorRun scratch = {};
  u32 ink = kEditorNoInk;
  return editor_mark_style(type, &scratch, &ink);
}

// Sets the fields of *into that run sets and into leaves at zero: the colors as a pair, the 1-bit
// fields, the position, the family and the weight. An em piece (oblique) under a run of a color
// and a slant keeps its slant and takes the color; a code piece under a run of a color keeps the
// mono face and takes the color.
inline void editor_fill(text::ColorRun* into, const text::ColorRun& run) {
  if (!into->light.a && !into->dark.a) {
    into->light = run.light;
    into->dark = run.dark;
  }
  into->oblique |= run.oblique;
  into->underline |= run.underline;
  into->strike |= run.strike;
  into->italic |= run.italic;
  if (into->position == text::RunPosition::Baseline) into->position = run.position;
  if (into->family == text::RunFamily::Element) into->family = run.family;
  if (!into->weight) into->weight = run.weight;
}

// style over segment bytes [from, to): merged into the run before when that one ends at from and
// styles alike; a style that sets nothing adds no run.
inline void editor_push_style(EditorCore* c, u32 from, u32 to, const text::ColorRun& style) {
  if (from >= to || (!text::detail::run_font(style) && !text::detail::run_paints(style))) return;
  if (c->seg_runs.len) {
    text::ColorRun& last = c->seg_runs.last();
    if (last.to == from && editor_same_style(last, style)) {
      last.to = to;
      return;
    }
  }
  text::ColorRun run = style;
  run.from = from;
  run.to = to;
  c->seg_runs.push(run);
}

// Asks each runs hook for the runs of block, which the owner of slot renders (once per hook per
// render: EditorStats::decoration_calls). A hook keeping a cache without a drop is reported after
// its first call. In debug builds, runs out of order, empty or past the block's content are
// reported once per hook and left out each time: [0, 3) then [7, 5) in "hello world!" renders
// without runs.
inline void editor_decorate(EditorCore* c, u32 slot, const model::Node* block) {
  c->deco_runs = false;
  const u32 n = c->decorations.len;
  if (!n) return;
  if (c->deco_caches.len < (slot + 1) * n) c->deco_caches.resize((slot + 1) * n);
  const model::Node* before = c->slots[slot].shown.node.get();
  const u32 size = (u32)block->content_size();
  for (u32 h = 0; h < n; ++h) {
    EditorDecoration& d = c->decorations[h];
    d.runs = {};
    d.next = 0;
    if (!d.hook->runs) continue;
    ++c->stats.decoration_calls;
    void** cache = &c->deco_caches[slot * n + h];
    const EditorDecorate info = {.state = c->view.state.get(),
                                 .block = block,
                                 .before = before,
                                 .cache = cache,
                                 .out = &d.out,
                                 .data = d.hook->data};
    Slice<const text::ColorRun> runs = d.hook->runs(info);
    const Str name = d.plugin->spec.name;
    if (*cache && !d.hook->drop && !d.cache_reported) {
      d.cache_reported = true;
      editor_misuse(c->site, "give the EditorDecorations a drop that frees it",
                    "plugin \"%.*s\" keeps a cache in EditorDecorate::cache without a drop", (int)name.len(), name.ptr);
    }
    if constexpr (IW_DEBUG) {
      for (u32 i = 0; i < runs.len; ++i) {
        const text::ColorRun& r = runs[i];
        if (r.from < r.to && r.to <= size && (!i || runs[i - 1].to <= r.from)) continue;
        if (!d.runs_reported) {
          d.runs_reported = true;
          editor_misuse(c->site, "give sorted, disjoint and nonempty runs inside the block's content",
                        "plugin \"%.*s\" gave run %u [%u, %u) in a block of %u offsets", (int)name.len(), name.ptr,
                        i + 1, r.from, r.to, size);
        }
        runs = {};
        break;
      }
    }
    d.runs = runs;
    c->deco_runs = c->deco_runs || runs.len;
  }
}

// A piece of a textblock's text that starts at content offset at, styled field by field: the
// view's own style of its marks (editor_mark_style), then the hooks' mark_style for the marks the
// view does not style, then the hooks' runs in priority order. A run left without a color draws in
// the element's (text/color_run.h): em over plain text sets only oblique. Each hook's runs are read
// from its next one on, as pieces come in order; runs out of order or empty are skipped and runs
// past the piece cut to it, so nothing a hook gives reads outside the segment.
inline void editor_append_decorated(EditorCore* c, Str text, const model::MarkSet* marks, u32 at, bool hover_link,
                                    u16 base_weight = 400) {
  const u32 seg = (u32)c->seg_text.len();
  c->seg_text.append(text);
  const u32 len = (u32)text.len();
  if (!len) return;
  text::ColorRun base = {};
  u32 ink = kEditorNoInk;
  for (u32 i = 0; i < model::set_count(marks); ++i) editor_mark_style((*marks)[i]->type, &base, &ink, base_weight);
  if (hover_link) base.underline = 1;
  if (ink != kEditorNoInk) {
    const EditorPalette& pal = editor_palette();
    base.light = pal.light[ink];
    base.dark = pal.dark[ink];
  }
  if (c->deco_styles) {
    for (u32 i = 0; i < model::set_count(marks); ++i) {
      const model::Mark* mark = (*marks)[i];
      if (editor_view_styles(mark->type)) continue;
      for (const EditorDecoration& d : c->decorations) {
        text::ColorRun style = {};
        if (d.hook->mark_style && d.hook->mark_style(mark, &style, d.hook->data)) {
          editor_fill(&base, style);
          break;
        }
      }
    }
  }
  const u32 end = at + len;
  for (u32 p = at; p < end;) {
    text::ColorRun style = base;
    u32 stop = end;
    for (EditorDecoration& d : c->decorations) {
      while (d.next < d.runs.len && (d.runs[d.next].to <= p || d.runs[d.next].from >= d.runs[d.next].to)) ++d.next;
      if (d.next == d.runs.len) continue;
      const text::ColorRun& r = d.runs[d.next];
      if (r.from <= p) {
        editor_fill(&style, r);
        stop = min(stop, r.to);
      } else {
        stop = min(stop, r.from);
      }
    }
    editor_push_style(c, seg + (p - at), seg + (stop - at), style);
    p = stop;
  }
}

// A piece of a textblock's text at content offset at: through the hooks while they style the
// textblock being rendered or marks.
inline void editor_append_at(EditorCore* c, Str text, const model::MarkSet* marks, u32 at, u16 base_weight = 400) {
  const bool hover_link = editor_hover_link_hit(c, marks, at, (u32)text.len());
  if (c->deco_runs || c->deco_styles) editor_append_decorated(c, text, marks, at, hover_link, base_weight);
  else editor_append(c, text, marks, hover_link, base_weight);
}

inline ui::Node* editor_flush(EditorCore* c, bool pre = false) {
  ui::Node* n = ui::txt(pre ? Str("whitespace-pre") : Str("whitespace-break-spaces"), ui::str(c->seg_text.str()),
                        {c->seg_runs.data, c->seg_runs.len});
  c->seg_text.clear();
  c->seg_runs.clear();
  return n;
}

// A chip: an inline node, or a leaf block's text. An inline node whose type does not wrap (an atom,
// by default) keeps its label on one line and moves whole to the next line when it does not fit. It
// is at most as wide as the line, its label cut with an ellipsis: a box wider than the line would
// push the empty text elements around it onto lines of their own.
// framed: the node is node-selected (its ring inside the chip, never cut by the list's clip).
// covered: a range selects it (the selection's color, a ring around it). A chip of a block a range
// covers whole takes the same through the block's --iw-chip and --iw-chip-ring (editor_block_body),
// so it renders no different class. look: a plugin's classes for the frame's ring or the range's
// color (editor_hooks.h), in place of ring-2 ring-inset ring-ring or bg-(--iw-sel).
inline ui::Node* editor_chip(EditorCore* c, const model::Node* node, bool framed, bool covered, Str look = Str()) {
  String& label = c->label;
  label.clear();
  if (node->type->to_text) node->type->to_text(node, label);
  if (!label.len()) node->append_text_content(label);
  if (!label.len()) label.append(node->type->name);
  static const Str classes[] = {
      "inline-block rounded-none bg-(--iw-chip) px-1 text-accent-foreground ring-1 ring-(--iw-chip-ring)",
      "inline-block rounded-none bg-(--iw-sel) px-1 text-accent-foreground ring-1 ring-selection-foreground",
      "inline-block rounded-none bg-(--iw-chip) px-1 text-accent-foreground ring-2 ring-inset ring-ring",
      "inline-block max-w-full rounded-none bg-(--iw-chip) px-1 text-accent-foreground whitespace-nowrap ring-1 "
      "ring-(--iw-chip-ring)",
      "inline-block max-w-full rounded-none bg-(--iw-sel) px-1 text-accent-foreground whitespace-nowrap ring-1 "
      "ring-selection-foreground",
      "inline-block max-w-full rounded-none bg-(--iw-chip) px-1 text-accent-foreground whitespace-nowrap ring-2 ring-inset "
      "ring-ring",
  };
  // The same without the part a look replaces: covered, then framed.
  static const Str bases[] = {
      "inline-block rounded-none px-1 text-accent-foreground ring-1 ring-selection-foreground",
      "inline-block rounded-none bg-(--iw-chip) px-1 text-accent-foreground",
      "inline-block max-w-full rounded-none px-1 text-accent-foreground whitespace-nowrap ring-1 ring-selection-foreground",
      "inline-block max-w-full rounded-none bg-(--iw-chip) px-1 text-accent-foreground whitespace-nowrap",
  };
  const bool nowrap = node->is_inline() && !node->type->wrappable;
  const bool is_mention = node->type->name == "mention";
  const bool is_page_link = node->type->name == "page_link";
  static const Str mention_classes[] = {
      "inline-block rounded-full bg-(--iw-mention-bg) px-1.5 py-0.5 text-primary-text font-medium ring-1 "
      "ring-(--iw-chip-ring)",
      "inline-block rounded-full bg-(--iw-sel) px-1.5 py-0.5 text-primary-text font-medium ring-1 ring-selection-foreground",
      "inline-block rounded-full bg-primary/15 px-1.5 py-0.5 text-primary-text font-medium ring-2 ring-inset ring-ring",
      "inline-block max-w-full rounded-full bg-(--iw-mention-bg) px-1.5 py-0.5 text-primary-text font-medium "
      "whitespace-nowrap ring-1 ring-(--iw-chip-ring)",
      "inline-block max-w-full rounded-full bg-(--iw-sel) px-1.5 py-0.5 text-primary-text font-medium whitespace-nowrap "
      "ring-1 ring-selection-foreground",
      "inline-block max-w-full rounded-full bg-primary/15 px-1.5 py-0.5 text-primary-text font-medium whitespace-nowrap "
      "ring-2 ring-inset ring-ring",
  };
  static const Str page_link_classes[] = {
      "inline-block cursor-pointer rounded-[4px] bg-(--iw-page-link-bg) hover:bg-primary/20 px-1.5 py-0.5 "
      "text-primary-text font-medium hover:underline ring-1 ring-(--iw-chip-ring)",
      "inline-block cursor-pointer rounded-[4px] bg-(--iw-sel) px-1.5 py-0.5 text-primary-text font-medium "
      "hover:underline ring-1 ring-selection-foreground",
      "inline-block cursor-pointer rounded-[4px] bg-primary/10 hover:bg-primary/20 px-1.5 py-0.5 text-primary-text "
      "font-medium hover:underline ring-2 ring-inset ring-ring",
      "inline-block max-w-full cursor-pointer rounded-[4px] bg-(--iw-page-link-bg) hover:bg-primary/20 px-1.5 py-0.5 "
      "text-primary-text font-medium whitespace-nowrap hover:underline ring-1 ring-(--iw-chip-ring)",
      "inline-block max-w-full cursor-pointer rounded-[4px] bg-(--iw-sel) px-1.5 py-0.5 text-primary-text font-medium "
      "whitespace-nowrap hover:underline ring-1 ring-selection-foreground",
      "inline-block max-w-full cursor-pointer rounded-[4px] bg-primary/10 hover:bg-primary/20 px-1.5 py-0.5 "
      "text-primary-text font-medium whitespace-nowrap hover:underline ring-2 ring-inset ring-ring",
  };
  ui::Node* text = ui::txt(nowrap ? Str("max-w-full text-ellipsis") : Str(), ui::str(label.str()));
  const u32 idx = (nowrap ? 3u : 0u) + (framed ? 2u : covered ? 1u : 0u);
  Str chip = is_mention ? mention_classes[idx] : is_page_link ? page_link_classes[idx] : classes[idx];
  if (!look.empty() && (framed || covered)) {
    const Str base = bases[(nowrap ? 2 : 0) + (framed ? 1 : 0)];
    chip = ui::fmt("%.*s %.*s", (int)base.len(), base.ptr, (int)look.len(), look.ptr);
  }
  ui::Node* out = ui::el(ui::Tag::Span, chip, text);
  if (is_mention) out->data("slot", "mention");
  else if (is_page_link) out->data("slot", "page-link");
  return out;
}

// The drawn mark framing the node at offset `at` of the block (-1: the block itself), or null.
inline const EditorMark* editor_framed(const EditorMark* drawn, u32 marks, i32 at) {
  for (u32 i = 0; i < marks; ++i)
    if (drawn[i].kind == EditorMarkKind::frame && drawn[i].at == at) return drawn + i;
  return nullptr;
}

// The drawn mark covering the chip at offset `at` of the textblock (a range selects it), or null.
inline const EditorMark* editor_covered(const EditorMark* drawn, u32 marks, i32 at) {
  for (u32 i = 0; i < marks; ++i)
    if (drawn[i].kind == EditorMarkKind::covered && drawn[i].at <= at && at <= drawn[i].end) return drawn + i;
  return nullptr;
}

// The owner's mark components (a box and a fill per caret or partial selection mark), its overlay
// when a range covers the whole block (under the content, as large as the block: no rect to place)
// and, when the block itself is node-selected, its ring over the content and inside the box (a
// block as wide as the list would lose an outer ring's sides to the list's clip), appended to
// kids[*k]. The overlay and the ring take the plugins' classes for block (editor_hooks.h). True when
// there are any: the block then positions them and isolates their stacking.
// filter: 0 = all marks (standard blocks), 1 = inner marks (code-block text surface: partial and
// non-gap caret), 2 = outer marks (code-block frame: full, frame, and gap cursor bar).
inline bool editor_mark_kids(const ui::Ref<EditorCore>& core, EditorCore* c, u32 slot, const model::Node* block,
                             u32 marks, ui::Node** kids, u32* k, u8 filter = 0) {
  const EditorMark* drawn = c->slots[slot].drawn.data;
  bool any = false;
  for (u32 i = 0; i < marks; ++i) {
    const EditorMarkKind kind = drawn[i].kind;
    if (kind == EditorMarkKind::frame || kind == EditorMarkKind::covered) continue;
    const bool is_inner = kind == EditorMarkKind::partial || (kind == EditorMarkKind::caret && !drawn[i].gap);
    if (filter == 1 && !is_inner) continue;
    if (filter == 2 && is_inner) continue;
    const u64 key = (1ull << 62) | (u64)kind << 16 | i;
    if (kind == EditorMarkKind::full) {
      Str classes = "pointer-events-none absolute inset-0 -z-10 bg-(--iw-sel)";
      const Str look = drawn[i].look ? editor_look(c, kind, block) : Str();
      if (!look.empty()) classes = ui::fmt("pointer-events-none absolute inset-0 -z-10 %.*s", (int)look.len(), look.ptr);
      kids[(*k)++] = ui::div(classes)->aria("hidden", "true")->key(key);
    } else {
      const EditorMarkProps props{
          .core = core, .slot = slot, .index = (u16)i, .kind = kind, .reserved = 0, .look = drawn[i].look};
      kids[(*k)++] = ui::component(editor_mark, props)->key(key);
    }
    any = true;
  }
  if (filter != 1) {
    if (const EditorMark* frame = editor_framed(drawn, marks, -1)) {
      Str classes = "pointer-events-none absolute inset-0 rounded-none ring-2 ring-inset ring-ring";
      const Str look = frame->look ? editor_look(c, EditorMarkKind::frame, block) : Str();
      if (!look.empty())
        classes = ui::fmt("pointer-events-none absolute inset-0 rounded-none %.*s", (int)look.len(), look.ptr);
      kids[(*k)++] = ui::div(classes)->aria("hidden", "true")->key((1ull << 62) | (u64)EditorMarkKind::frame << 16);
      any = true;
    }
  }
  return any;
}

inline void editor_code_lang_label(Str raw, String* out) {
  out->clear();
  usize a = 0, b = raw.len();
  while (a < b && (raw[a] == ' ' || raw[a] == '\t' || raw[a] == '\r' || raw[a] == '\n')) ++a;
  while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t' || raw[b - 1] == '\r' || raw[b - 1] == '\n')) --b;
  if (a == b) {
    out->append("code");
    return;
  }
  for (usize i = a; i < b; ++i) {
    const char ch = raw[i];
    out->append(ch >= 'A' && ch <= 'Z' ? (char)(ch + 32) : ch);
  }
}

inline void editor_code_gutter_text(u32 lines, String* out) {
  out->clear();
  if (lines == 0) lines = 1;
  char buf[16];
  for (u32 i = 1; i <= lines; ++i) {
    if (i > 1) out->append('\n');
    u32 v = i, len = 0;
    do {
      buf[len++] = (char)('0' + (v % 10));
      v /= 10;
    } while (v);
    while (len) out->append(buf[--len]);
  }
}

struct EditorCodeCopyProps {
  static constexpr bool memo_equal_keeps_references = true;
  ui::Ref<EditorCore> core;
  u64 key = 0;
  bool operator==(const EditorCodeCopyProps& o) const {
    return core.index == o.core.index && core.gen == o.core.gen && key == o.key;
  }
};

inline ui::Node* editor_code_copy_button(const EditorCodeCopyProps& p) {
  const ui::StateHandle<u32> feedback = ui::use_state<u32>(0);
  ui::use_timeout([feedback] { feedback.set(0); }, feedback.get() ? 1500.0 : -1.0, feedback.get());
  const bool copied = feedback.get() != 0;
  const Str label = copied ? Str("Copied") : Str("Copy code");
  const ui::Ref<EditorCore> core = p.core;
  const u64 key = p.key;
  return ui::el(ui::Tag::Button,
                "flex size-5 shrink-0 cursor-pointer items-center justify-center rounded bg-transparent "
                "text-muted-foreground transition-colors outline-none hover:text-foreground "
                "focus-visible:ring-1 focus-visible:ring-ring select-none",
                ui::icon("size-3", copied ? ui::icons::Check : ui::icons::Copy))
      ->tab_index(-1)
      ->attr("type", "button")
      ->attr("title", label)
      ->aria("label", label)
      ->aria("live", "polite")
      ->data("slot", "code-block-copy")
      ->data("copied", copied ? Str("true") : Str("false"))
      ->on(ui::EventType::PointerDown,
           [](ui::Event& e) {
             e.stop_propagation();
             e.prevent_default();
           })
      ->on_click([core, key, feedback](ui::Event& e) {
        e.stop_propagation();
        EditorCore* c = core.ptr();
        if (!c) return;
        const u32* sp = c->slot_of_key.find(key);
        if (!sp || *sp >= c->slots.len || !c->slots[*sp].live) return;
        const model::Node* block = c->slots[*sp].shown.node.get();
        if (!block || !block->type->code) return;
        String text;
        block->append_text_content(text);
        bool ok = false;
        if (c->on_copy_code) {
          ok = c->on_copy_code(text.str());
        } else if (ui::Document* doc = c->ui ? c->ui->document() : nullptr;
                   doc && doc->text_input && doc->text_input->host.clipboard_write) {
          ok = doc->text_input->host.clipboard_write(text.str(), platform::Selection::Clipboard);
        }
        if (ok) feedback.update([](u32& v) { ++v; });
      });
}

// Top-level vertical spacing for VirtualList rows. VirtualList measures each row's border box
// (excluding CSS margins), so spaced blocks wrap their owner element in a zero-margin padding div.
inline Str editor_row_spacing(const model::Node* block, bool is_first = false) {
  if (block->type->code) return is_first ? Str("pb-1.5") : Str("py-1.5");
  if (block->type->name == "horizontal_rule") return is_first ? Str("pb-2.5") : Str("py-2.5");
  if (block->type->name == "blockquote") return is_first ? Str("pb-2") : Str("py-2");
  if (block->type->name == "callout") return is_first ? Str("pb-1.5") : Str("py-1.5");
  if (block->type->name == "toggle") return is_first ? Str("pb-1") : Str("py-1");
  if (block->type->name == "table") return is_first ? Str("pb-2") : Str("py-2");
  if (block->type->name == "image") return is_first ? Str("pb-2") : Str("py-2");
  if (block->type->name == "attachment") return is_first ? Str("pb-1.5") : Str("py-1.5");
  if (block->type->name == "bullet_list" || block->type->name == "ordered_list" || block->type->name == "task_list")
    return is_first ? Str("pb-1.5") : Str("py-1.5");
  if (block->type->name == "heading") {
    const i32 level = block->attr("level").int_or(1);
    if (level <= 1) return "pb-3";
    if (level == 2) return is_first ? Str("pb-2") : Str("pt-5 pb-2");
    if (level == 3) return is_first ? Str("pb-1.5") : Str("pt-4 pb-1.5");
    return is_first ? Str("pb-1") : Str("pt-3 pb-1");
  }
  return "pb-2";
}

constexpr u8 kChildInCallout = 1 << 0;
constexpr u8 kChildTaskChecked = 1 << 1;
constexpr u8 kChildListFollow = 1 << 2;
constexpr u8 kChildInTableHeader = 1 << 3;
constexpr u8 kChildInTableCell = 1 << 4;
constexpr u8 kChildTableFixed = 1 << 5;
constexpr u8 kChildInToggle = 1 << 6;
constexpr u8 kChildInBlockquote = 1 << 7;

// marked: the block shows marks, absolutely positioned in its own stacking context.
// nested: the block is inside a container (blockquote/callout/toggle/list) where normal margins apply.
inline Str editor_textblock_classes(const model::Node* block, bool marked, bool nested, u8 child_flags = 0) {
  if (block->type->code)
    return nested ? Str("relative isolate my-1.5 flex w-full min-w-0 flex-col overflow-hidden rounded-none border "
                        "border-border bg-code text-foreground")
                  : Str("relative isolate flex w-full min-w-0 flex-col overflow-hidden rounded-none border "
                        "border-border bg-code text-foreground");
  if (block->type->name == "heading") {
    if (child_flags & kChildInCallout)
      return marked ? Str("relative isolate mb-1 min-h-5 text-sm font-semibold leading-5 text-card-foreground")
                    : Str("mb-1 min-h-5 text-sm font-semibold leading-5 text-card-foreground");
    const i32 level = block->attr("level").int_or(1);
    if (level <= 1) {
      if (nested)
        return marked ? Str("relative isolate mb-3 min-h-6 text-4xl font-bold tracking-tight leading-[1.2] text-foreground")
                      : Str("mb-3 min-h-6 text-4xl font-bold tracking-tight leading-[1.2] text-foreground");
      return marked ? Str("relative isolate min-h-6 text-4xl font-bold tracking-tight leading-[1.2] text-foreground")
                    : Str("min-h-6 text-4xl font-bold tracking-tight leading-[1.2] text-foreground");
    }
    if (level == 2) {
      if (nested)
        return marked ? Str("relative isolate mt-5 mb-2 min-h-6 border-b border-border pb-2 text-2xl font-bold "
                            "tracking-tight leading-[1.3] text-foreground")
                      : Str("mt-5 mb-2 min-h-6 border-b border-border pb-2 text-2xl font-bold tracking-tight "
                            "leading-[1.3] text-foreground");
      return marked ? Str("relative isolate min-h-6 border-b border-border pb-2 text-2xl font-bold tracking-tight "
                          "leading-[1.3] text-foreground")
                    : Str("min-h-6 border-b border-border pb-2 text-2xl font-bold tracking-tight leading-[1.3] "
                          "text-foreground");
    }
    if (level == 3) {
      if (nested)
        return marked ? Str("relative isolate mt-4 mb-1.5 min-h-6 text-xl font-semibold tracking-tight leading-[1.35] "
                            "text-foreground")
                      : Str("mt-4 mb-1.5 min-h-6 text-xl font-semibold tracking-tight leading-[1.35] text-foreground");
      return marked ? Str("relative isolate min-h-6 text-xl font-semibold tracking-tight leading-[1.35] text-foreground")
                    : Str("min-h-6 text-xl font-semibold tracking-tight leading-[1.35] text-foreground");
    }
    if (level == 4) {
      if (nested)
        return marked ? Str("relative isolate mt-3 mb-1 min-h-6 text-lg font-semibold leading-[1.4] text-foreground")
                      : Str("mt-3 mb-1 min-h-6 text-lg font-semibold leading-[1.4] text-foreground");
      return marked ? Str("relative isolate min-h-6 text-lg font-semibold leading-[1.4] text-foreground")
                    : Str("min-h-6 text-lg font-semibold leading-[1.4] text-foreground");
    }
    if (level == 5) {
      if (nested)
        return marked ? Str("relative isolate mt-3 mb-1 min-h-6 text-base font-semibold leading-[1.4] text-foreground")
                      : Str("mt-3 mb-1 min-h-6 text-base font-semibold leading-[1.4] text-foreground");
      return marked ? Str("relative isolate min-h-6 text-base font-semibold leading-[1.4] text-foreground")
                    : Str("min-h-6 text-base font-semibold leading-[1.4] text-foreground");
    }
    if (nested)
      return marked ? Str("relative isolate mt-3 mb-1 min-h-6 text-sm font-semibold leading-[1.4] text-muted-foreground")
                    : Str("mt-3 mb-1 min-h-6 text-sm font-semibold leading-[1.4] text-muted-foreground");
    return marked ? Str("relative isolate min-h-6 text-sm font-semibold leading-[1.4] text-muted-foreground")
                  : Str("min-h-6 text-sm font-semibold leading-[1.4] text-muted-foreground");
  }
  if (block->type->name == "toggle_summary")
    return marked ? Str("relative isolate min-h-5 text-sm font-semibold leading-5 text-foreground")
                  : Str("min-h-5 text-sm font-semibold leading-5 text-foreground");
  if (nested) {
    const bool follow = (child_flags & kChildListFollow) != 0;
    if (child_flags & kChildInCallout)
      return marked ? Str("relative isolate min-h-5 text-sm leading-5")
                    : Str("min-h-5 text-sm leading-5");
    if (child_flags & kChildInTableHeader) {
      if (follow)
        return marked ? Str("relative isolate mt-1 min-h-5 text-sm font-semibold leading-5 text-foreground")
                      : Str("mt-1 min-h-5 text-sm font-semibold leading-5 text-foreground");
      return marked ? Str("relative isolate min-h-5 text-sm font-semibold leading-5 text-foreground")
                    : Str("min-h-5 text-sm font-semibold leading-5 text-foreground");
    }
    if (child_flags & kChildInTableCell) {
      if (follow)
        return marked ? Str("relative isolate mt-1 min-h-5 text-sm leading-5 text-foreground")
                      : Str("mt-1 min-h-5 text-sm leading-5 text-foreground");
      return marked ? Str("relative isolate min-h-5 text-sm leading-5 text-foreground")
                    : Str("min-h-5 text-sm leading-5 text-foreground");
    }
    if (child_flags & kChildInToggle)
      return marked ? Str("relative isolate min-h-5 text-sm leading-6")
                    : Str("min-h-5 text-sm leading-6");
    if (child_flags & kChildInBlockquote)
      return marked ? Str("relative isolate min-h-6 text-base leading-7")
                    : Str("min-h-6 text-base leading-7");
    if (child_flags & kChildTaskChecked) {
      if (follow)
        return marked ? Str("relative isolate mt-1.5 min-h-6 text-base leading-7 text-muted-foreground line-through")
                      : Str("mt-1.5 min-h-6 text-base leading-7 text-muted-foreground line-through");
      return marked ? Str("relative isolate min-h-6 text-base leading-7 text-muted-foreground line-through")
                    : Str("min-h-6 text-base leading-7 text-muted-foreground line-through");
    }
    if (follow)
      return marked ? Str("relative isolate mt-1.5 min-h-6 text-base leading-7")
                    : Str("mt-1.5 min-h-6 text-base leading-7");
    return marked ? Str("relative isolate min-h-6 text-base leading-7")
                  : Str("min-h-6 text-base leading-7");
  }
  return marked ? Str("relative isolate min-h-6 text-base leading-7 text-foreground")
                : Str("min-h-6 text-base leading-7 text-foreground");
}

// Base font weight matching editor_textblock_classes: 700 for H1/H2, 600 for callout heading,
// H3-H6, toggle_summary, and nested table header cells, and 400 otherwise.
inline u16 editor_textblock_weight(const model::Node* block, bool nested, u8 child_flags = 0) {
  if (block->type->code) return 400;
  if (block->type->name == "heading") {
    if (child_flags & kChildInCallout) return 600;
    return block->attr("level").int_or(1) <= 2 ? 700 : 600;
  }
  if (block->type->name == "toggle_summary") return 600;
  if (nested && (child_flags & kChildInTableHeader)) return 600;
  return 400;
}

// A block that paints its own background, over the overlay that a range covering its container
// whole paints under the container's content, so it gets a full mark of its own
// (editor_place_opaque).
inline bool editor_opaque(const model::Node* block) {
  return block->type->code || block->type->name == "callout" || block->type->name == "blockquote";
}

// The placeholder textblock `block` shows (EditorPlaceholder), or none: only while it is empty
// and no IME composition is active. With only_current (or current_block_text), only while it shows
// the main caret (drawn: its marks as it renders them).
inline Str editor_placeholder_of(const EditorCore* c, const model::Node* block, const EditorMark* drawn, u32 marks) {
  if (!c->placeholder_on || c->view.composing || block->content_size() != 0) return Str();
  bool caret = false;
  for (u32 i = 0; i < marks && !caret; ++i) caret = drawn[i].kind == EditorMarkKind::caret && !drawn[i].extra;
  if (c->placeholder_current && !caret) return Str();
  if (c->doc_empty && c->placeholder_text.len() && c->view.state->doc->child(0) == block) return c->placeholder_text.str();
  if (c->placeholder_block) {
    const Str s = c->placeholder_block(block);
    if (s.len()) return s;
  }
  if (caret && c->placeholder_current_block) return c->placeholder_current_block(block);
  return Str();
}

// The placeholder's classes: over the block's first line, where its text starts (inside a code
// block's padding).
inline Str editor_hint_classes(const model::Node* block) {
  return block->type->code ? Str("pointer-events-none absolute top-3 start-0 end-4 truncate text-muted-foreground")
                           : Str("pointer-events-none absolute inset-x-0 top-0 truncate text-muted-foreground");
}

// start: where the content begins when the preedit may show in this textblock, else -1. marks: the
// slot's drawn marks, shown after the content (a frame on a chip shows on the chip). An empty
// textblock without a preedit shows its placeholder over its first line, under the marks.
inline ui::Node* editor_textblock(ui::Ref<EditorCore> core, EditorCore* c, u32 slot,
                                  const model::Node* block, i32 start, u32 marks, bool nested, u8 child_flags) {
  EditorPreedit& pe = c->preedit;
  if (start >= 0 && (!pe.active || pe.from < start || pe.from > start + block->content_size())) start = -1;
  if (start >= 0) {
    pe.marks = editor_preedit_marks(c);  // computed while the last set is held: interning finds it again
    pe.marks_schema = model::SchemaRef(block->type->schema);
  }
  const EditorMark* drawn = c->slots[slot].drawn.data;
  const Str hint = start < 0 ? editor_placeholder_of(c, block, drawn, marks) : Str();
  const bool is_code_block = block->type->code;
  const u16 base_weight = editor_textblock_weight(block, nested, child_flags);
  bool has_code = false;
  bool has_hl = false;
  if (!is_code_block) {
    block->for_each([&](const model::Node* child, i32, i32) {
      if (!child->is_text() || !model::set_count(child->marks)) return;
      if (!has_code && editor_has_code_mark(child->marks)) has_code = true;
      if (!has_hl && editor_has_mark_named(child->marks, "highlight")) has_hl = true;
    });
  }
  if (!has_code) c->slots[slot].code_rects.clear();
  if (!has_hl) c->slots[slot].hl_rects.clear();
  editor_set_has_code(c, slot, has_code || has_hl);
  const u32 hl_pills = has_hl ? c->slots[slot].hl_rects.len : 0;
  const u32 pills = has_code ? c->slots[slot].code_rects.len : 0;
  ui::Node** kids = ui::alloc<ui::Node*>(2 * (u32)block->child_count() + 2 + hl_pills + pills + marks + (hint.empty() ? 0 : 1));
  u32 k = 0;
  c->seg_text.clear();
  c->seg_runs.clear();
  if (c->hover_link_slot == slot) {
    c->render_hover_from = c->hover_link_from;
    c->render_hover_to = c->hover_link_to;
  } else {
    c->render_hover_from = -1;
    c->render_hover_to = -1;
  }
  editor_decorate(c, slot, block);
  bool done = start < 0;  // the preedit shows already (or not here)
  u32 code_lines = 1;
  auto count_newlines = [](Str s) -> u32 {
    u32 n = 0;
    for (usize i = 0; i < s.len(); ++i)
      if (s[i] == '\n') ++n;
    return n;
  };
  block->for_each([&](const model::Node* child, i32 offset, i32) {
    const i32 at = start + offset, end = at + child->node_size();
    if (editor_texty(child)) {
      const Str text = child->is_text() ? child->text() : Str("\n");
      if (!done && pe.from < end) {
        const i32 cut = pe.from - at;
        editor_append_at(c, sub(text, 0, (usize)cut), child->marks, (u32)offset, base_weight);
        editor_append_preedit(c, pe.marks.get(), base_weight);
        done = true;
        const i32 rest = max(pe.to - at, cut);
        if (pe.to < end) editor_append_at(c, sub(text, (usize)rest), child->marks, (u32)(offset + rest), base_weight);
      } else if (done && start >= 0 && at < pe.to) {
        if (pe.to < end)
          editor_append_at(c, sub(text, (usize)(pe.to - at)), child->marks, (u32)(offset + pe.to - at), base_weight);
      } else {
        editor_append_at(c, text, child->marks, (u32)offset, base_weight);
      }
      return;
    }
    if (!done && pe.from <= at) {
      editor_append_preedit(c, pe.marks.get(), base_weight);
      done = true;
    }
    if (is_code_block) code_lines += count_newlines(c->seg_text.str());
    kids[k++] = editor_flush(c, is_code_block);  // a chip the preedit replaces still ends its segment
    if (start < 0 || pe.from >= pe.to || at < pe.from || end > pe.to) {
      const EditorMark* frame = editor_framed(drawn, marks, offset);
      const EditorMark* cover = frame ? nullptr : editor_covered(drawn, marks, offset);
      Str look;
      if (frame && frame->look) look = editor_look(c, EditorMarkKind::frame, child);
      else if (cover && cover->look) look = editor_look(c, EditorMarkKind::covered, block);
      kids[k++] = editor_chip(c, child, frame != nullptr, cover != nullptr, look);
    }
  });
  if (!done) editor_append_preedit(c, pe.marks.get(), base_weight);
  if (is_code_block) code_lines += count_newlines(c->seg_text.str());
  kids[k++] = editor_flush(c, is_code_block);
  c->render_hover_from = -1;
  c->render_hover_to = -1;
  if (is_code_block) {
    if (!hint.empty())
      kids[k++] = ui::txt(editor_hint_classes(block), ui::str(hint))->aria("hidden", "true");
    editor_mark_kids(core, c, slot, block, marks, kids, &k, 1);
    ui::Node* content =
        ui::div("relative isolate flex min-w-full w-fit min-h-[44px] flex-col py-3 pe-4 font-mono text-[13px] "
                "leading-5 text-foreground whitespace-pre",
                Slice<ui::Node*>(kids, k))
            ->data("slot", "code-block-content")
            ->ref(c->slots[slot].text_element);
    ui::Node* scroller =
        ui::div("min-w-0 flex-1 overflow-x-auto scrollbar-thin scrollbar-thumb-foreground/12 "
                "scrollbar-hover:scrollbar-thumb-foreground/25",
                content)
            ->data("slot", "code-block-scroll")
            ->on(ui::EventType::Scroll, [core](ui::Event&) {
              if (EditorCore* ec = core.ptr(); ec && ec->on_scroll) {
                Fn<void()> fn = ec->on_scroll;
                fn();
              }
            });
    editor_code_gutter_text(code_lines, &c->code_gutter);
    ui::Node* gutter =
        ui::div("shrink-0 select-none pointer-events-none border-e border-border py-3 ps-2.5 pe-2.5 me-3.5 min-w-9 "
                "text-right font-mono text-[13px] leading-5 tabular-nums text-muted-foreground/70",
                ui::txt("w-full whitespace-pre text-right", ui::str(c->code_gutter.str())))
            ->data("slot", "code-block-gutter")
            ->aria("hidden", "true");
    ui::Node* body = ui::div("flex w-full min-w-0 items-stretch", gutter, scroller)->data("slot", "code-block-body");

    editor_code_lang_label(block->attr("language").str(), &c->code_lang);
    const Str lang_str = ui::str(c->code_lang.str());
    ui::Node* header_left =
        ui::div("flex min-w-0 items-center gap-1.5",
                ui::icon("size-3.5 shrink-0 text-muted-foreground", ui::icons::FileCode)->aria("hidden", "true"),
                ui::txt("shrink-0 font-mono text-[11px] font-medium tracking-[0.02em] leading-none "
                        "text-muted-foreground/85",
                        lang_str)
                    ->data("slot", "code-block-lang"));
    ui::Node* copy_btn =
        ui::component(editor_code_copy_button, EditorCodeCopyProps{.core = core, .key = c->slots[slot].key})
            ->key(c->slots[slot].key);
    ui::Node* header =
        ui::div("flex h-8 shrink-0 select-none items-center justify-between gap-2 border-b border-border/60 bg-code "
                "px-3",
                header_left, copy_btn)
            ->data("slot", "code-block-header")
            ->on(ui::EventType::PointerDown, [](ui::Event& e) {
              e.stop_propagation();
              e.prevent_default();
            });

    ui::Node** outer_kids = ui::alloc<ui::Node*>(2 + marks);
    u32 ok = 0;
    outer_kids[ok++] = header;
    outer_kids[ok++] = body;
    editor_mark_kids(core, c, slot, block, marks, outer_kids, &ok, 2);
    return ui::div(editor_textblock_classes(block, true, nested, child_flags), Slice<ui::Node*>(outer_kids, ok))
        ->data("slot", "code-block")
        ->data("language", lang_str);
  }
  for (u32 i = 0; i < hl_pills; ++i) {
    const Rect& r = c->slots[slot].hl_rects[i];
    kids[k++] = ui::div("pointer-events-none absolute left-[var(--hl-x)] top-[var(--hl-y)] w-[var(--hl-w)] "
                        "h-[var(--hl-h)] -z-10 rounded-[2px] bg-yellow-200 dark:bg-yellow-400/30")
                    ->var("--hl-x", ui::fmt("%.2fpx", r.x0))
                    ->var("--hl-y", ui::fmt("%.2fpx", r.y0))
                    ->var("--hl-w", ui::fmt("%.2fpx", r.x1 - r.x0))
                    ->var("--hl-h", ui::fmt("%.2fpx", r.y1 - r.y0))
                    ->data("slot", "inline-highlight")
                    ->aria("hidden", "true")
                    ->key((1ull << 60) | i);
  }
  for (u32 i = 0; i < pills; ++i) {
    const Rect& r = c->slots[slot].code_rects[i];
    kids[k++] = ui::div("pointer-events-none absolute left-[var(--cp-x)] top-[var(--cp-y)] w-[var(--cp-w)] "
                        "h-[var(--cp-h)] -z-10 rounded-[4px] bg-muted")
                    ->var("--cp-x", ui::fmt("%.2fpx", r.x0))
                    ->var("--cp-y", ui::fmt("%.2fpx", r.y0))
                    ->var("--cp-w", ui::fmt("%.2fpx", r.x1 - r.x0))
                    ->var("--cp-h", ui::fmt("%.2fpx", r.y1 - r.y0))
                    ->data("slot", "inline-code")
                    ->aria("hidden", "true")
                    ->key((1ull << 61) | i);
  }
  // Painted only: no press, caret or move reaches it (they read the text elements before it).
  if (!hint.empty())
    kids[k++] = ui::txt(editor_hint_classes(block), ui::str(hint))->aria("hidden", "true");
  const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
  ui::Node* out = ui::div(editor_textblock_classes(block, marked || !hint.empty() || pills > 0 || hl_pills > 0, nested, child_flags),
                          Slice<ui::Node*>(kids, k));
  if (block->type->name == "heading") {
    const i32 level = clamp(block->attr("level").int_or(1), 1, 6);
    static constexpr Str kLevels[] = {"1", "2", "3", "4", "5", "6"};
    out->data("slot", "heading")->data("level", kLevels[level - 1]);
  } else if (block->type->name == "toggle_summary") {
    out->data("slot", "toggle-summary");
  }
  return out;
}

// A nested block: its own component, so a keystroke builds only the blocks on the way down to the
// textblock it changed. Props compare bytewise: the same node, preedit position and serial skip.
struct EditorChildProps {
  ui::Ref<EditorCore> core;
  const model::Node* node = nullptr;  // kept alive by the parent's EditorShown and the child's own
  i32 pos = -1;     // the position before node when the preedit shows in it, else -1
  u32 serial = 0;   // the preedit's serial when it shows in node, else 0
  u64 key = 0;      // the child's key: its registry slot's
  u32 parent = kEditorNoSlot;  // the registry slot of the owner showing the parent block
  u8 flags = 0;
  u8 list_depth = 0;
  u8 ordered_depth = 0;
  u8 pad_ = 0;
};

inline ui::Node* editor_block_child(const EditorChildProps& p);

struct EditorCalloutLook {
  Str variant;
  ui::components::CalloutVariant lib_variant = ui::components::CalloutVariant::Info;
};

inline EditorCalloutLook editor_callout_look(const model::Node* block) {
  const Str raw = block->attr("variant").str();
  if (raw == "warning") return {"warning", ui::components::CalloutVariant::Warning};
  if (raw == "success" || raw == "tip") return {"success", ui::components::CalloutVariant::Tip};
  if (raw == "error" || raw == "danger") return {"error", ui::components::CalloutVariant::Danger};
  if (raw == "note") return {"note", ui::components::CalloutVariant::Info};
  return {"info", ui::components::CalloutVariant::Info};
}

// Keys of a container's children follow them as row keys follow the top-level blocks.
inline void editor_child_keys(EditorCore* c, EditorShown* shown, const model::Node* block) {
  const model::Node* old = shown->node.get();
  if (old == block) return;
  const u32 n = (u32)block->child_count();
  if (old && !old->is_textblock() && !old->is_leaf() && shown->keys.len == (u32)old->child_count()) {
    editor_splice_keys(c, shown->keys, editor_splice(old->content(), block->content()));
  } else {
    shown->keys.clear();
    for (u32 i = 0; i < n; ++i) shown->keys.push(c->next_key++);
  }
  IW_ASSERT(shown->keys.len == n);
}

inline Str editor_bullet_list_classes(u8 depth, bool nested, bool follow, bool marked) {
  static constexpr Str kTop[3][2] = {
      {"pl-6 list-disc text-base leading-7 text-foreground marker:text-muted-foreground",
       "relative isolate pl-6 list-disc text-base leading-7 text-foreground marker:text-muted-foreground"},
      {"pl-6 list-[circle] text-base leading-7 text-foreground marker:text-muted-foreground",
       "relative isolate pl-6 list-[circle] text-base leading-7 text-foreground marker:text-muted-foreground"},
      {"pl-6 list-[square] text-base leading-7 text-foreground marker:text-muted-foreground",
       "relative isolate pl-6 list-[square] text-base leading-7 text-foreground marker:text-muted-foreground"},
  };
  static constexpr Str kFollow[3][2] = {
      {"mt-1.5 pl-6 list-disc text-base leading-7 marker:text-muted-foreground",
       "relative isolate mt-1.5 pl-6 list-disc text-base leading-7 marker:text-muted-foreground"},
      {"mt-1.5 pl-6 list-[circle] text-base leading-7 marker:text-muted-foreground",
       "relative isolate mt-1.5 pl-6 list-[circle] text-base leading-7 marker:text-muted-foreground"},
      {"mt-1.5 pl-6 list-[square] text-base leading-7 marker:text-muted-foreground",
       "relative isolate mt-1.5 pl-6 list-[square] text-base leading-7 marker:text-muted-foreground"},
  };
  static constexpr Str kNested[3][2] = {
      {"pl-6 list-disc text-base leading-7 marker:text-muted-foreground",
       "relative isolate pl-6 list-disc text-base leading-7 marker:text-muted-foreground"},
      {"pl-6 list-[circle] text-base leading-7 marker:text-muted-foreground",
       "relative isolate pl-6 list-[circle] text-base leading-7 marker:text-muted-foreground"},
      {"pl-6 list-[square] text-base leading-7 marker:text-muted-foreground",
       "relative isolate pl-6 list-[square] text-base leading-7 marker:text-muted-foreground"},
  };
  const u8 d = min<u8>(depth, 2);
  if (!nested) return kTop[d][marked ? 1 : 0];
  return follow ? kFollow[d][marked ? 1 : 0] : kNested[d][marked ? 1 : 0];
}

inline Str editor_ordered_list_classes(u8 tier, u8 depth, bool nested, bool follow, bool marked) {
  static constexpr Str kStyle[3] = {"list-decimal", "list-[lower-alpha]", "list-[lower-roman]"};
  static constexpr Str kPad[4] = {"pl-6", "pl-8", "pl-10", "pl-12"};
  const Str ls = kStyle[min<u8>(depth, 2)];
  const Str pl = kPad[min<u8>(tier, 3)];
  if (!nested) {
    return ui::fmt("%s%.*s %.*s text-base leading-7 text-foreground marker:tabular-nums marker:text-muted-foreground",
                   marked ? "relative isolate " : "", (int)pl.len(), pl.ptr, (int)ls.len(), ls.ptr);
  }
  return ui::fmt("%s%s%.*s %.*s text-base leading-7 marker:tabular-nums marker:text-muted-foreground",
                 marked ? "relative isolate " : "", follow ? "mt-1.5 " : "", (int)pl.len(), pl.ptr, (int)ls.len(),
                 ls.ptr);
}

// Contextual actions dropdown menu for a table block (dedicated sub-component so DropdownMenu
// hooks stay isolated from editor_block_row's polymorphic block body).
struct EditorTableMenuProps {
  ui::Ref<EditorCore> core;
  u32 slot = kEditorNoSlot;
  u32 open_serial = 0;
  u8 is_open = 0;
  u8 disabled = 0;
  bool operator==(const EditorTableMenuProps& o) const {
    return core.index == o.core.index && core.gen == o.core.gen && slot == o.slot && open_serial == o.open_serial &&
           is_open == o.is_open && disabled == o.disabled;
  }
};

inline ui::Node* editor_table_menu(const EditorTableMenuProps& p) {
  const ui::Ref<EditorCore> core = p.core;
  const u32 slot = p.slot;
  const bool is_open = p.is_open != 0 && p.disabled == 0;
  const bool disabled = p.disabled != 0;
  EditorCore* c = core.ptr();

  bool can_add_row_before = false;
  bool can_add_row_after = false;
  bool can_delete_row = false;
  bool can_add_col_before = false;
  bool can_add_col_after = false;
  bool can_delete_col = false;
  bool can_header_row = false;
  bool can_header_col = false;
  bool has_header_row = false;
  bool has_header_col = false;
  bool can_merge = false;
  bool can_split = false;
  bool can_delete_table = false;

  if (is_open && c && c->view.state) {
    const model::EditorState& st = *c->view.state;
    auto probe = [&](const model::Command& cmd) -> bool {
      return model::run_command(cmd, st, nullptr, nullptr);
    };
    can_add_row_before = probe(model::add_row_before());
    can_add_row_after = probe(model::add_row_after());
    can_delete_row = probe(model::delete_row());
    can_add_col_before = probe(model::add_column_before());
    can_add_col_after = probe(model::add_column_after());
    can_delete_col = probe(model::delete_column());
    can_header_row = probe(model::toggle_header_row());
    can_header_col = probe(model::toggle_header_column());
    can_merge = probe(model::merge_cells());
    can_split = probe(model::split_cell());
    can_delete_table = probe(model::delete_table());

    const i32 pos = editor_slot_pos(c, slot);
    const model::Node* table = (pos >= 0 && pos < st.doc->content_size()) ? st.doc->node_at(pos) : nullptr;
    if (table && table->type->name == "table" && table->child_count() > 0) {
      const model::Node* first_row = table->child(0);
      has_header_row = first_row->child_count() > 0;
      for (i32 ci = 0; ci < first_row->child_count(); ++ci) {
        if (first_row->child(ci)->type->name != "table_header") {
          has_header_row = false;
          break;
        }
      }
      const model::TableMapRef map = model::table_map(table);
      if (map && map->width > 0 && map->height > 0 && map->map.len >= (u32)(map->width * map->height)) {
        has_header_col = true;
        for (i32 r = 0; r < map->height; ++r) {
          const i32 cell_off = map->map[(u32)(r * map->width)];
          const model::Node* cell = cell_off >= 0 ? table->node_at(cell_off) : nullptr;
          if (!cell || cell->type->name != "table_header") {
            has_header_col = false;
            break;
          }
        }
      }
    }
  }

  auto make_item = [&](Str label, EditorTableAction action, bool enabled, bool destructive = false) -> ui::Node* {
    return ui::components::DropdownMenuItem(
        {.destructive = destructive,
         .disabled = !enabled,
         .on_select =
             [core, slot, action](ui::Event&) {
               if (EditorCore* ec = core.ptr()) editor_table_menu_run(ec, slot, action);
             }},
        label);
  };
  auto make_check = [&](Str label, EditorTableAction action, bool checked, bool enabled) -> ui::Node* {
    return ui::components::DropdownMenuCheckboxItem(
        {.checked = checked,
         .disabled = !enabled,
         .on_select =
             [core, slot, action](ui::Event&) {
               if (EditorCore* ec = core.ptr()) editor_table_menu_run(ec, slot, action);
             }},
        label);
  };

  const Str trigger_cls =
      disabled
          ? Str("inline-flex size-6 shrink-0 cursor-default items-center justify-center rounded-none border "
                "border-border/60 bg-background/90 text-muted-foreground opacity-0 pointer-events-none")
          : is_open
                ? Str("inline-flex size-6 shrink-0 cursor-pointer items-center justify-center rounded-none border "
                      "border-border bg-accent text-foreground opacity-100 shadow-xs")
                : Str("inline-flex size-6 shrink-0 cursor-pointer items-center justify-center rounded-none border "
                      "border-border/80 bg-background/95 text-muted-foreground opacity-0 shadow-xs transition-opacity "
                      "group-hover/table:opacity-100 focus-visible:opacity-100 hover:bg-accent hover:text-foreground");

  ui::Node* trigger_btn = ui::el(ui::Tag::Button, trigger_cls, ui::icon("size-3.5", ui::icons::Ellipsis))
                              ->tab_index(-1)
                              ->disabled(disabled)
                              ->aria("label", "Table actions")
                              ->data("slot", "table-menu-trigger")
                              ->test_id("table-menu-trigger");

  ui::Node* content = ui::components::DropdownMenuContent(
      {.classes = "w-48",
       .side = ui::SideBottom,
       .align = ui::overlay::AnchoredAlign::End,
       .loop = true,
       .on = {.on_close_auto_focus =
                  [core](ui::Event& e) {
                    e.prevent_default();
                    if (EditorCore* ec = core.ptr()) editor_keep_focus(ec);
                  }}},
      make_item("Add row above", EditorTableAction::AddRowBefore, can_add_row_before),
      make_item("Add row below", EditorTableAction::AddRowAfter, can_add_row_after),
      make_item("Delete row", EditorTableAction::DeleteRow, can_delete_row),
      ui::components::DropdownMenuSeparator({}),
      make_item("Add column left", EditorTableAction::AddColBefore, can_add_col_before),
      make_item("Add column right", EditorTableAction::AddColAfter, can_add_col_after),
      make_item("Delete column", EditorTableAction::DeleteCol, can_delete_col),
      ui::components::DropdownMenuSeparator({}),
      make_check("Header row", EditorTableAction::ToggleHeaderRow, has_header_row, can_header_row),
      make_check("Header column", EditorTableAction::ToggleHeaderCol, has_header_col, can_header_col),
      ui::components::DropdownMenuSeparator({}),
      make_item("Merge cells", EditorTableAction::MergeCells, can_merge),
      make_item("Split cell", EditorTableAction::SplitCell, can_split),
      ui::components::DropdownMenuSeparator({}),
      make_item("Delete table", EditorTableAction::DeleteTable, can_delete_table, true));

  ui::Node* menu = ui::components::DropdownMenu(
      {.open = is_open,
       .on_open_change =
           [core, slot](bool open) {
             if (EditorCore* ec = core.ptr()) editor_set_table_menu(ec, slot, open);
           },
       .modal = true},
      ui::components::DropdownMenuTrigger({.disabled = disabled}, trigger_btn), content);

  return ui::div("absolute top-1 right-7 z-20", menu)
      ->data("slot", "table-menu")
      ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); });
}

// Inline alt-text / caption draft owned by one editor_image_block instance. Stored inside a
// ui::Ref so event handlers only capture [core, slot, meta] (20 bytes).
struct EditorImageMetaState {
  bool open = false;
  u32 rev = 0;
  const model::Node* node_ptr = nullptr;
  String alt;
  String caption;
  ui::StateHandle<u32> tick;
};

inline void editor_image_meta_open(EditorCore* ec, u32 slot, EditorImageMetaState* st) {
  if (!st || !ec || !ec->view.editable || ec->view.composing || ec->modal_open) return;
  model::StateRef keep;
  i32 pos = -1;
  const model::Node* nd = nullptr;
  if (!editor_control_target(ec, slot, "image", &keep, &pos, &nd)) return;
  st->alt.clear();
  st->alt.append(nd->attr("alt").str());
  st->caption.clear();
  const model::Value& tv = nd->attr("title");
  if (tv.is_string()) st->caption.append(tv.str());
  st->node_ptr = nd;
  st->open = true;
  ++st->rev;
  if (st->tick.alive()) st->tick.update([](u32& v) { ++v; });
}

inline void editor_image_meta_save(EditorCore* ec, u32 slot, EditorImageMetaState* st) {
  if (!st || !ec) return;
  editor_image_commit_meta(ec, slot, st->alt.str(), st->caption.str());
  st->open = false;
  if (st->tick.alive()) st->tick.update([](u32& v) { ++v; });
  editor_keep_focus(ec);
}

inline void editor_image_meta_cancel(EditorCore* ec, EditorImageMetaState* st) {
  if (st) {
    st->open = false;
    if (st->tick.alive()) st->tick.update([](u32& v) { ++v; });
  }
  if (ec) editor_keep_focus(ec);
}

struct EditorImageBlockProps {
  ui::Ref<EditorCore> core;
  u32 slot = kEditorNoSlot;
  const model::Node* node = nullptr;
  u32 doc_dir_rev = 0;
  f32 preview_w = 0.0f;
  u8 selected = 0;
  u8 editable = 1;
  u8 controls_disabled = 0;
  bool operator==(const EditorImageBlockProps& o) const {
    return core.index == o.core.index && core.gen == o.core.gen && slot == o.slot && node == o.node &&
           doc_dir_rev == o.doc_dir_rev && preview_w == o.preview_w && selected == o.selected &&
           editable == o.editable && controls_disabled == o.controls_disabled;
  }
};

inline ui::Node* editor_image_block(const EditorImageBlockProps& p) {
  const ui::Ref<ui::Element*> block_ref = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<ui::Element*> frame_ref = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<EditorImageMetaState> meta = ui::use_ref(EditorImageMetaState{});
  const ui::StateHandle<u32> meta_tick = ui::use_state<u32>(0);
  (void)meta_tick.get();
  EditorImageMetaState* ms = meta.ptr();
  if (ms) {
    ms->tick = meta_tick;
    if (!p.editable || p.controls_disabled || (ms->open && ms->node_ptr != p.node)) ms->open = false;
  }
  EditorCore* c = p.core.ptr();
  const model::Node* node = p.node;
  const Str src = node ? node->attr("src").str() : Str();
  const Str alt = node ? node->attr("alt").str() : Str();
  const Str caption = (node && node->attr("title").is_string()) ? node->attr("title").str() : Str();
  Str align = node ? node->attr("align").str() : Str("center");
  if (align != "left" && align != "center" && align != "right") align = "center";
  const f32 stored_w = node ? editor_app::media_parse_width_px(node->attr("width")) : 0.0f;
  const f32 active_w = p.preview_w > 0.0f ? p.preview_w : stored_w;
  const bool resizing = p.preview_w > 0.0f;

  const bool is_remote = editor_app::media_is_remote_http_url(src);
  String resolved;
  const bool can_decode =
      !src.empty() && !is_remote && editor_app::media_resolve_path(c ? c->doc_dir.str() : Str(), src, &resolved);
  // Unconditional hook call; empty Str returns ImageStatus::Idle without disk I/O.
  const ui::ImageStatus status = ui::use_image_status(can_decode ? resolved.str() : Str());

  const bool can_edit = p.editable != 0 && p.controls_disabled == 0;
  const bool meta_open = ms && ms->open && can_edit;

  const ui::Ref<EditorCore> core = p.core;
  const u32 slot = p.slot;

  // Frame inner visual: decoded image, loading state, or crisp missing/alt fallback box.
  ui::Node* visual = nullptr;
  Str status_name = "fallback";
  if (can_decode && status == ui::ImageStatus::Loaded) {
    status_name = "loaded";
    const Str img_cls =
        active_w > 0.0f ? Str("block w-full h-auto rounded-[2px]") : Str("block max-w-full h-auto rounded-[2px]");
    visual = ui::img(img_cls, ui::str(resolved.str()), ui::str(alt))
                 ->data("slot", "image-img");
  } else if (can_decode && status == ui::ImageStatus::Loading) {
    status_name = "loading";
    const Str base = fs::path_name(src);
    ui::Node** lk = ui::alloc<ui::Node*>(2);
    lk[0] = ui::icon("size-5 text-muted-foreground", ui::icons::Image)->aria("hidden", "true");
    lk[1] = ui::div("text-xs text-muted-foreground truncate max-w-full",
                    ui::fmt("Loading %.*s...", (int)base.len(), base.ptr));
    visual = ui::div("rounded-[2px] border border-border bg-muted/40 px-4 py-6 flex flex-col items-center justify-center "
                     "gap-1.5 text-center select-none",
                     Slice<ui::Node*>(lk, 2))
                 ->data("slot", "image-loading");
  } else {
    bool exists_file = false;
    if (can_decode) {
      i64 fsz = -1;
      bool fdir = false;
      exists_file = editor_app::media_stat_file(resolved.str(), &fsz, &fdir) && !fdir;
    }
    const bool is_data_img = editor_app::media_is_safe_data_image_uri(src);
    const bool is_blocked =
        !src.empty() && !is_remote && !is_data_img &&
        (editor_app::media_is_unc_or_decoded(src) || editor_app::media_has_scheme_prefix(src));
    Str headline;
    Str detail;
    if (!alt.empty()) {
      headline = ui::str(alt);
      if (is_remote) detail = ui::fmt("Remote image: %.*s", (int)src.len(), src.ptr);
      else if (is_data_img) detail = "Embedded raster image";
      else if (src.empty()) detail = "Empty image source";
      else if (is_blocked) detail = "Blocked unsafe image source";
      else if (!can_decode) detail = ui::fmt("Save document to resolve %.*s", (int)src.len(), src.ptr);
      else if (exists_file) detail = ui::fmt("Could not decode image: %.*s", (int)src.len(), src.ptr);
      else detail = ui::fmt("Image not found: %.*s", (int)src.len(), src.ptr);
    } else if (is_remote) {
      headline = "Remote image preview unavailable";
      detail = ui::str(src);
    } else if (is_data_img) {
      headline = "Embedded raster image";
    } else if (src.empty()) {
      headline = "Image missing source";
    } else if (is_blocked) {
      headline = "Blocked unsafe image source";
    } else if (!can_decode) {
      headline = "Save document to load relative image";
      detail = ui::str(src);
    } else if (exists_file) {
      headline = "Could not decode image";
      detail = ui::str(src);
    } else {
      headline = "Image not found";
      detail = ui::str(src);
    }
    ui::Node** fk = ui::alloc<ui::Node*>(3);
    u32 fn = 0;
    fk[fn++] = ui::icon("size-6 text-muted-foreground", ui::icons::Image)->aria("hidden", "true");
    fk[fn++] = ui::div("text-sm font-medium text-foreground max-w-full truncate", headline)
                   ->data("slot", "image-fallback-title");
    if (!detail.empty()) {
      fk[fn++] = ui::div("text-xs text-muted-foreground max-w-full truncate", detail)
                     ->data("slot", "image-fallback-detail");
    }
    visual = ui::div("rounded-[2px] border border-dashed border-border bg-muted/40 px-4 py-6 flex flex-col items-center "
                     "justify-center gap-1.5 text-center select-none",
                     Slice<ui::Node*>(fk, fn))
                 ->data("slot", "image-fallback");
  }

  // Build frame children: visual + optional toolbar + optional resize handles + width badge.
  ui::Node** frame_kids = ui::alloc<ui::Node*>(5);
  u32 fkn = 0;
  frame_kids[fkn++] = visual;

  if (can_edit) {
    auto make_align_btn = [&](Str target, ui::IconId ic, Str label) -> ui::Node* {
      const bool active = align == target;
      const Str bcls = active ? Str("inline-flex size-6 items-center justify-center rounded-none bg-accent text-foreground")
                              : Str("inline-flex size-6 items-center justify-center rounded-none text-muted-foreground "
                                    "hover:bg-accent hover:text-foreground");
      ui::Node* b = ui::el(ui::Tag::Button, bcls, ui::icon("size-3.5", ic))
                        ->aria("label", label)
                        ->aria("pressed", active ? Str("true") : Str("false"))
                        ->data("align-btn", target)
                        ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); });
      if (target == "left") {
        b->on_click([core, slot](ui::Event& e) {
          e.stop_propagation();
          if (EditorCore* ec = core.ptr()) editor_image_set_align(ec, slot, "left");
        });
      } else if (target == "center") {
        b->on_click([core, slot](ui::Event& e) {
          e.stop_propagation();
          if (EditorCore* ec = core.ptr()) editor_image_set_align(ec, slot, "center");
        });
      } else {
        b->on_click([core, slot](ui::Event& e) {
          e.stop_propagation();
          if (EditorCore* ec = core.ptr()) editor_image_set_align(ec, slot, "right");
        });
      }
      return b;
    };

    const Str edit_cls =
        meta_open ? Str("inline-flex h-6 items-center gap-1 rounded-none bg-accent px-1.5 text-[11px] font-medium text-foreground")
                  : Str("inline-flex h-6 items-center gap-1 rounded-none px-1.5 text-[11px] font-medium "
                        "text-muted-foreground hover:bg-accent hover:text-foreground");
    ui::Node* edit_btn = ui::el(ui::Tag::Button, edit_cls, ui::icon("size-3", ui::icons::Pencil), ui::txt("", "Details"))
                             ->aria("label", "Edit alt text and caption")
                             ->aria("expanded", meta_open ? Str("true") : Str("false"))
                             ->data("slot", "image-edit-meta")
                             ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); })
                             ->on_click([core, slot, meta](ui::Event& e) {
                               e.stop_propagation();
                               EditorImageMetaState* st = meta.ptr();
                               EditorCore* ec = core.ptr();
                               if (!st || !ec || !ec->view.editable || ec->view.composing || ec->modal_open) return;
                               if (st->open) {
                                 editor_image_meta_cancel(ec, st);
                                 return;
                               }
                               editor_image_meta_open(ec, slot, st);
                             });

    ui::Node** tb_kids = ui::alloc<ui::Node*>(5);
    tb_kids[0] = make_align_btn("left", ui::icons::AlignLeft, "Align image left");
    tb_kids[1] = make_align_btn("center", ui::icons::AlignCenter, "Align image center");
    tb_kids[2] = make_align_btn("right", ui::icons::AlignRight, "Align image right");
    tb_kids[3] = ui::div("mx-0.5 h-3.5 w-px bg-border")->aria("hidden", "true");
    tb_kids[4] = edit_btn;
    const Str tb_vis = (p.selected || meta_open) ? Str("opacity-100") : Str("opacity-0 group-hover:opacity-100");
    frame_kids[fkn++] =
        ui::div(ui::fmt("absolute top-2 right-2 z-20 flex items-center gap-0.5 rounded-none border border-border "
                        "bg-popover/95 p-0.5 shadow-sm transition-opacity %.*s",
                        (int)tb_vis.len(), tb_vis.ptr),
                Slice<ui::Node*>(tb_kids, 5))
            ->data("slot", "image-toolbar")
            ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); });

    const Str handle_vis = (p.selected || resizing) ? Str("opacity-100") : Str("opacity-0 group-hover:opacity-100");
    auto make_handle = [&](bool is_right) -> ui::Node* {
      const Str pos_cls = is_right ? Str("right-1") : Str("left-1");
      ui::Node* h =
          ui::div(ui::fmt("absolute top-1/2 %.*s z-20 -translate-y-1/2 flex h-10 w-2.5 cursor-ew-resize items-center "
                          "justify-center rounded-full border border-border bg-background/90 shadow-xs "
                          "transition-opacity %.*s",
                          (int)pos_cls.len(), pos_cls.ptr, (int)handle_vis.len(), handle_vis.ptr))
              ->data("slot", "image-resize-handle")
              ->data("side", is_right ? Str("right") : Str("left"))
              ->aria("label", is_right ? Str("Resize image from right edge") : Str("Resize image from left edge"));
      if (is_right) {
        h->on(ui::EventType::PointerDown, [core, slot, frame_ref, block_ref](ui::Event& e) {
          if (EditorCore* ec = core.ptr())
            editor_image_resize_begin(ec, slot, 1, frame_ref.get(), block_ref.get(), e);
        });
      } else {
        h->on(ui::EventType::PointerDown, [core, slot, frame_ref, block_ref](ui::Event& e) {
          if (EditorCore* ec = core.ptr())
            editor_image_resize_begin(ec, slot, -1, frame_ref.get(), block_ref.get(), e);
        });
      }
      h->on(ui::EventType::PointerMove, [core](ui::Event& e) {
        if (EditorCore* ec = core.ptr()) editor_image_resize_move(ec, e);
      });
      h->on(ui::EventType::PointerUp, [core](ui::Event& e) {
        if (EditorCore* ec = core.ptr()) editor_image_resize_end(ec, e, true);
      });
      h->on(ui::EventType::PointerCancel, [core](ui::Event& e) {
        if (EditorCore* ec = core.ptr()) editor_image_resize_end(ec, e, false);
      });
      return h;
    };
    frame_kids[fkn++] = make_handle(false);
    frame_kids[fkn++] = make_handle(true);
  }

  if (resizing) {
    frame_kids[fkn++] =
        ui::div("pointer-events-none absolute bottom-2 right-2 z-20 rounded-none bg-popover/95 px-1.5 py-0.5 text-[11px] "
                "font-mono text-foreground border border-border shadow-xs",
                ui::fmt("%dpx", (int)lroundf(active_w)))
            ->data("slot", "image-width-badge");
  }

  Str width_cls;
  if (active_w > 0.0f) {
    width_cls = ui::fmt("w-[%dpx] max-w-full", (int)lroundf(active_w));
  } else if (can_decode && status == ui::ImageStatus::Loaded) {
    width_cls = "max-w-full";
  } else {
    width_cls = "w-full max-w-[480px]";
  }
  const Str ring_cls = p.selected ? Str("ring-2 ring-primary ring-offset-2 ring-offset-background rounded-none") : Str();
  ui::Node* frame = ui::div(ui::fmt("relative %.*s %.*s", (int)width_cls.len(), width_cls.ptr,
                                    (int)ring_cls.len(), ring_cls.ptr),
                            Slice<ui::Node*>(frame_kids, fkn))
                        ->ref(frame_ref)
                        ->data("slot", "image-frame")
                        ->data("align", align)
                        ->data("status", status_name);
  if (active_w > 0.0f) frame->data("width", ui::fmt("%d", (int)lroundf(active_w)));

  // Outer column: frame + caption or inline alt/caption editor.
  ui::Node** col_kids = ui::alloc<ui::Node*>(2);
  u32 ckn = 0;
  col_kids[ckn++] = frame;

  if (meta_open) {
    ui::Node* alt_in =
        ui::components::Input(ui::components::InputProps{
                                  .classes = "h-7 w-full border-border bg-background",
                                  .placeholder = "Describe this image...",
                                  .default_value = ui::str(ms->alt.str()),
                                  .on_input =
                                      [meta](ui::Event& e) {
                                        if (EditorImageMetaState* st = meta.ptr()) {
                                          st->alt.clear();
                                          st->alt.append(e.text);
                                        }
                                      }})
            ->key((u64)ms->rev * 2u + 1u)
            ->aria("label", "Alt text")
            ->test_id("image-alt-input")
            ->on(ui::EventType::KeyDown, [core, slot, meta](ui::Event& e) {
              if (e.prevented || e.mods || (e.target && e.target->text_field() && e.target->text_field()->ime.active))
                return;
              if (e.key == platform::Key::Enter) {
                e.prevent_default();
                e.stop_propagation();
                editor_image_meta_save(core.ptr(), slot, meta.ptr());
              } else if (e.key == platform::Key::Escape) {
                e.prevent_default();
                e.stop_propagation();
                editor_image_meta_cancel(core.ptr(), meta.ptr());
              }
            });

    ui::Node* cap_in =
        ui::components::Input(ui::components::InputProps{
                                  .classes = "h-7 w-full border-border bg-background",
                                  .placeholder = "Optional caption...",
                                  .default_value = ui::str(ms->caption.str()),
                                  .on_input =
                                      [meta](ui::Event& e) {
                                        if (EditorImageMetaState* st = meta.ptr()) {
                                          st->caption.clear();
                                          st->caption.append(e.text);
                                        }
                                      }})
            ->key((u64)ms->rev * 2u + 2u)
            ->aria("label", "Caption")
            ->test_id("image-caption-input")
            ->on(ui::EventType::KeyDown, [core, slot, meta](ui::Event& e) {
              if (e.prevented || e.mods || (e.target && e.target->text_field() && e.target->text_field()->ime.active))
                return;
              if (e.key == platform::Key::Enter) {
                e.prevent_default();
                e.stop_propagation();
                editor_image_meta_save(core.ptr(), slot, meta.ptr());
              } else if (e.key == platform::Key::Escape) {
                e.prevent_default();
                e.stop_propagation();
                editor_image_meta_cancel(core.ptr(), meta.ptr());
              }
            });

    ui::Node* save_btn =
        ui::el(ui::Tag::Button,
               "inline-flex h-7 items-center rounded bg-primary px-2.5 text-xs font-medium text-primary-foreground "
               "hover:bg-primary/90",
               "Save")
            ->test_id("image-meta-save")
            ->on_click([core, slot, meta](ui::Event& e) {
              e.stop_propagation();
              editor_image_meta_save(core.ptr(), slot, meta.ptr());
            });
    ui::Node* cancel_btn =
        ui::el(ui::Tag::Button,
               "inline-flex h-7 items-center rounded border border-border bg-background px-2.5 text-xs font-medium "
               "text-foreground hover:bg-accent",
               "Cancel")
            ->test_id("image-meta-cancel")
            ->on_click([core, meta](ui::Event& e) {
              e.stop_propagation();
              editor_image_meta_cancel(core.ptr(), meta.ptr());
            });

    ui::Node** rows = ui::alloc<ui::Node*>(3);
    rows[0] = ui::div("flex flex-col gap-1",
                      ui::div("text-[11px] font-medium text-muted-foreground", "Alt text"), alt_in);
    rows[1] = ui::div("flex flex-col gap-1",
                      ui::div("text-[11px] font-medium text-muted-foreground", "Caption"), cap_in);
    rows[2] = ui::div("flex items-center justify-end gap-1.5 pt-0.5", cancel_btn, save_btn);
    col_kids[ckn++] =
        ui::div("mt-2 w-full max-w-[420px] rounded-none border border-border bg-popover p-2.5 shadow-sm flex flex-col gap-2",
                Slice<ui::Node*>(rows, 3))
            ->data("slot", "image-meta-editor")
            ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); });
  } else if (!caption.empty()) {
    ui::Node* cap =
        ui::div(can_edit ? Str("mt-1.5 max-w-full cursor-pointer text-xs text-muted-foreground hover:text-foreground")
                         : Str("mt-1.5 max-w-full text-xs text-muted-foreground"),
                ui::str(caption))
            ->data("slot", "image-caption");
    if (can_edit) {
      cap->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); })
          ->on_click([core, slot, meta](ui::Event& e) {
            e.stop_propagation();
            editor_image_meta_open(core.ptr(), slot, meta.ptr());
          });
    }
    col_kids[ckn++] = cap;
  }

  const Str outer_cls = align == "left"    ? Str("group relative flex w-full flex-col items-start")
                        : align == "right" ? Str("group relative flex w-full flex-col items-end")
                                           : Str("group relative flex w-full flex-col items-center");
  ui::Node* out = ui::div(outer_cls, Slice<ui::Node*>(col_kids, ckn))
                      ->ref(block_ref)
                      ->data("slot", "image-block")
                      ->data("align", align);
  if (p.selected) out->data("selected", "true");
  return out;
}

inline ui::IconId editor_attachment_icon(Str name, Str mime) {
  if (editor_app::media_is_image_file(name) || (mime.len() >= 6 && sub(mime, 0, 6) == "image/"))
    return ui::icons::FileImage;
  if (mime.len() >= 6 && sub(mime, 0, 6) == "audio/") return ui::icons::FileMusic;
  if (mime.len() >= 6 && sub(mime, 0, 6) == "video/") return ui::icons::FileVideoCamera;
  if (editor_app::media_ends_with_ci(name, ".zip") || editor_app::media_ends_with_ci(name, ".tar") ||
      editor_app::media_ends_with_ci(name, ".gz") || editor_app::media_ends_with_ci(name, ".tgz") ||
      editor_app::media_ends_with_ci(name, ".7z") || editor_app::media_ends_with_ci(name, ".rar"))
    return ui::icons::FileArchive;
  if (editor_app::media_ends_with_ci(name, ".csv") || editor_app::media_ends_with_ci(name, ".xls") ||
      editor_app::media_ends_with_ci(name, ".xlsx"))
    return ui::icons::FileSpreadsheet;
  if (editor_app::media_ends_with_ci(name, ".json") || editor_app::media_ends_with_ci(name, ".xml") ||
      editor_app::media_ends_with_ci(name, ".html") || editor_app::media_ends_with_ci(name, ".htm") ||
      editor_app::media_ends_with_ci(name, ".css") || editor_app::media_ends_with_ci(name, ".js") ||
      editor_app::media_ends_with_ci(name, ".ts") || editor_app::media_ends_with_ci(name, ".c") ||
      editor_app::media_ends_with_ci(name, ".cpp") || editor_app::media_ends_with_ci(name, ".h") ||
      editor_app::media_ends_with_ci(name, ".hpp") || editor_app::media_ends_with_ci(name, ".py") ||
      editor_app::media_ends_with_ci(name, ".rs") || editor_app::media_ends_with_ci(name, ".go") ||
      editor_app::media_ends_with_ci(name, ".sh"))
    return ui::icons::FileCode;
  if (editor_app::media_ends_with_ci(name, ".pdf") || editor_app::media_ends_with_ci(name, ".txt") ||
      editor_app::media_ends_with_ci(name, ".md") || editor_app::media_ends_with_ci(name, ".markdown") ||
      editor_app::media_ends_with_ci(name, ".doc") || editor_app::media_ends_with_ci(name, ".docx") ||
      (mime.len() >= 5 && sub(mime, 0, 5) == "text/"))
    return ui::icons::FileText;
  return ui::icons::Paperclip;
}

struct EditorAttachmentBlockProps {
  ui::Ref<EditorCore> core;
  u32 slot = kEditorNoSlot;
  const model::Node* node = nullptr;
  u32 doc_dir_rev = 0;
  u8 selected = 0;
  u8 controls_disabled = 0;
  bool operator==(const EditorAttachmentBlockProps& o) const {
    return core.index == o.core.index && core.gen == o.core.gen && slot == o.slot && node == o.node &&
           doc_dir_rev == o.doc_dir_rev && selected == o.selected && controls_disabled == o.controls_disabled;
  }
};

inline ui::Node* editor_attachment_block(const EditorAttachmentBlockProps& p) {
  EditorCore* c = p.core.ptr();
  const model::Node* node = p.node;
  const Str href = node ? node->attr("href").str() : Str();
  const Str raw_name = node ? node->attr("name").str() : Str();
  const Str base = !href.empty() ? fs::path_name(href) : Str();
  const Str display_name = !raw_name.empty() ? raw_name : (!base.empty() ? base : Str("Attachment"));
  const Str mime = node ? node->attr("mime").str() : Str();
  i64 size_bytes = -1;
  if (node) {
    const model::Value& sv = node->attr("size");
    if (sv.is_number() && sv.number_or(-1.0) >= 0.0) size_bytes = (i64)sv.number_or(-1.0);
  }
  const bool is_remote = editor_app::media_is_remote_http_url(href);
  String resolved;
  const bool has_resolved =
      !href.empty() && !is_remote && editor_app::media_resolve_path(c ? c->doc_dir.str() : Str(), href, &resolved);
  bool missing_local = false;
  if (has_resolved) {
    i64 stat_size = -1;
    bool is_dir = false;
    if (editor_app::media_stat_file(resolved.str(), &stat_size, &is_dir) && !is_dir) {
      if (size_bytes < 0 && stat_size >= 0) size_bytes = stat_size;
    } else {
      missing_local = true;
    }
  }

  String meta_line;
  if (size_bytes >= 0) {
    String sz;
    editor_app::media_format_size(size_bytes, sz);
    meta_line.append(sz.str());
  }
  if (!mime.empty()) {
    if (meta_line.len()) meta_line.append(" - ");
    meta_line.append(mime);
  }
  if (missing_local) {
    if (meta_line.len()) meta_line.append(" - ");
    meta_line.append("Missing file");
  } else if (is_remote && !meta_line.len()) {
    meta_line.append(href);
  } else if (!meta_line.len() && !href.empty()) {
    meta_line.append(href);
  }

  const ui::IconId ic = editor_attachment_icon(display_name, mime);
  const ui::Ref<EditorCore> core = p.core;
  const u32 slot = p.slot;
  const bool actions_disabled = p.controls_disabled != 0 || href.empty();

  ui::Node* icon_box = ui::div("flex size-9 shrink-0 items-center justify-center rounded-none bg-muted text-muted-foreground",
                               ui::icon("size-4", ic))
                           ->aria("hidden", "true");

  ui::Node** info_kids = ui::alloc<ui::Node*>(2);
  u32 ik = 0;
  info_kids[ik++] = ui::div("truncate text-sm font-medium text-foreground", ui::str(display_name))
                        ->data("slot", "attachment-name");
  if (meta_line.len()) {
    info_kids[ik++] = ui::div("truncate text-xs text-muted-foreground", ui::str(meta_line.str()))
                          ->data("slot", "attachment-meta");
  }
  ui::Node* info_col = ui::div("min-w-0 flex-1 flex flex-col gap-0.5", Slice<ui::Node*>(info_kids, ik));

  ui::Node** btn_kids = ui::alloc<ui::Node*>(2);
  u32 bk = 0;
  ui::Node* open_btn =
      ui::el(ui::Tag::Button,
             "inline-flex h-7 items-center gap-1 rounded-none border border-border bg-background px-2 text-xs "
             "font-medium text-foreground hover:bg-accent disabled:opacity-50",
             ui::icon("size-3.5", ui::icons::ExternalLink), ui::txt("", "Open"))
          ->data("slot", "attachment-open")
          ->aria("label", "Open attachment")
          ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); })
          ->on_click([core, slot](ui::Event& e) {
            e.stop_propagation();
            EditorCore* ec = core.ptr();
            if (!ec || !ec->on_open_attachment || ec->modal_open || ec->view.composing || !ec->view.state) return;
            const i32 pos = editor_slot_pos(ec, slot);
            if (pos < 0) return;
            const model::Node* nd = ec->view.state->doc->node_at(pos);
            if (!nd || nd->type->name != "attachment") return;
            const Str h = nd->attr("href").str();
            if (!h.empty()) ec->on_open_attachment(h);
          });
  if (actions_disabled) open_btn->disabled();
  btn_kids[bk++] = open_btn;

  if (!is_remote && !href.empty()) {
    ui::Node* reveal_btn =
        ui::el(ui::Tag::Button,
               "inline-flex h-7 items-center gap-1 rounded-none border border-border bg-background px-2 text-xs "
               "font-medium text-muted-foreground hover:bg-accent hover:text-foreground disabled:opacity-50",
               ui::icon("size-3.5", ui::icons::FolderOpen), ui::txt("", "Reveal"))
            ->data("slot", "attachment-reveal")
            ->aria("label", "Reveal attachment in folder")
            ->on(ui::EventType::PointerDown, [](ui::Event& e) { e.stop_propagation(); })
            ->on_click([core, slot](ui::Event& e) {
              e.stop_propagation();
              EditorCore* ec = core.ptr();
              if (!ec || !ec->on_reveal_attachment || ec->modal_open || ec->view.composing || !ec->view.state) return;
              const i32 pos = editor_slot_pos(ec, slot);
              if (pos < 0) return;
              const model::Node* nd = ec->view.state->doc->node_at(pos);
              if (!nd || nd->type->name != "attachment") return;
              const Str h = nd->attr("href").str();
              if (!h.empty()) ec->on_reveal_attachment(h);
            });
    if (actions_disabled) reveal_btn->disabled();
    btn_kids[bk++] = reveal_btn;
  }

  ui::Node* actions = ui::div("flex shrink-0 items-center gap-1.5", Slice<ui::Node*>(btn_kids, bk));

  ui::Node** card_kids = ui::alloc<ui::Node*>(3);
  card_kids[0] = icon_box;
  card_kids[1] = info_col;
  card_kids[2] = actions;
  const Str card_cls =
      p.selected
          ? Str("flex items-center gap-3 rounded-none border border-primary bg-card px-3.5 py-2.5 text-card-foreground "
                "ring-2 ring-primary/30 select-none")
          : Str("flex items-center gap-3 rounded-none border border-border bg-card px-3.5 py-2.5 text-card-foreground "
                "hover:bg-accent/40 select-none");
  ui::Node* card = ui::div(card_cls, Slice<ui::Node*>(card_kids, 3))
                       ->data("slot", "attachment-card")
                       ->data("missing", missing_local ? Str("true") : Str("false"));
  if (p.selected) card->data("selected", "true");
  return card;
}

// pos: the position before block when the preedit shows in it, else -1. slot: block's owner; marks:
// its drawn marks, shown after the children.
inline ui::Node* editor_container(ui::Ref<EditorCore> core, EditorCore* c, u32 slot,
                                  const model::Node* block, i32 pos, u32 marks, bool nested, u8 parent_flags,
                                  u8 list_depth, u8 ordered_depth) {
  EditorShown* shown = &c->slots[slot].shown;  // children render later: no slot is added meanwhile
  editor_child_keys(c, shown, block);
  const EditorPreedit& pe = c->preedit;
  const Str type_name = block->type->name;
  const bool is_callout = type_name == "callout";
  const bool is_toggle = type_name == "toggle";
  const bool is_blockquote = type_name == "blockquote";
  const bool is_bullet = type_name == "bullet_list";
  const bool is_ordered = type_name == "ordered_list";
  const bool is_task_list = type_name == "task_list";
  const bool is_list_item = type_name == "list_item";
  const bool is_task_item = type_name == "task_item";
  const bool is_table = type_name == "table";
  const bool is_table_row = type_name == "table_row";
  const bool is_table_header = type_name == "table_header";
  const bool is_table_cell = type_name == "table_cell";
  const bool toggle_open = !is_toggle || block->attr("open").truthy();
  const bool task_checked = is_task_item && block->attr("checked").truthy();
  const u8 next_depth = is_bullet ? (u8)min<u32>((u32)list_depth + 1u, 2u) : list_depth;
  const u8 next_ol_depth = is_ordered ? (u8)min<u32>((u32)ordered_depth + 1u, 2u) : ordered_depth;

  Array<i32> table_widths;
  bool table_all_widths = false;
  if (is_table) {
    if (c->table_resize.active && c->table_resize.table_slot == slot && c->table_resize.widths.len > 0) {
      table_widths.resize(c->table_resize.widths.len);
      for (u32 i = 0; i < c->table_resize.widths.len; ++i) table_widths[i] = c->table_resize.widths[i];
      table_all_widths = true;
    } else {
      editor_table_colwidths(block, table_widths, &table_all_widths);
    }
  }

  ui::Node** kids = ui::alloc<ui::Node*>((u32)block->child_count() + marks + 2);
  u32 k = 0;
  block->for_each([&](const model::Node* child, i32 offset, i32 index) {
    if (is_toggle && !toggle_open && index > 0) return;
    const i32 at = pos < 0 ? -1 : pos + 1 + offset;
    const bool shows = at >= 0 && pe.active && pe.from > at && pe.from < at + child->node_size();
    const u64 key = shown->keys[(u32)index];
    u8 cf = is_callout ? kChildInCallout : 0;
    if (is_toggle && index > 0) cf |= kChildInToggle;
    if (is_blockquote) cf |= kChildInBlockquote;
    if (task_checked && child->is_textblock()) cf |= kChildTaskChecked;
    if (index > 0 && (is_bullet || is_ordered || is_list_item || is_table_header || is_table_cell))
      cf |= kChildListFollow;
    if (is_table_header) cf |= kChildInTableHeader;
    if (is_table_cell) cf |= kChildInTableCell;
    if (is_table && table_all_widths) cf |= kChildTableFixed;
    if (is_table_row && (parent_flags & kChildTableFixed)) cf |= kChildTableFixed;
    const EditorChildProps props{.core = core,
                                 .node = child,
                                 .pos = shows ? at : -1,
                                 .serial = shows ? pe.serial : 0,
                                 .key = key,
                                 .parent = slot,
                                 .flags = cf,
                                 .list_depth = next_depth,
                                 .ordered_depth = next_ol_depth};
    kids[k++] = ui::component(editor_block_child, props)->key(key);
  });
  const bool editable = c->view.editable;
  if (is_table) {
    ui::Node* colgroup = nullptr;
    i32 total_w = 0;
    if (table_widths.len > 0) {
      ui::Node** cols = ui::alloc<ui::Node*>(table_widths.len);
      for (u32 i = 0; i < table_widths.len; ++i) {
        if (table_widths[i] > 0) {
          total_w += table_widths[i];
          cols[i] = ui::div("table-column w-[var(--col-w)]")->var("--col-w", ui::fmt("%dpx", table_widths[i]));
        } else {
          cols[i] = ui::div("table-column");
        }
      }
      colgroup = ui::div("table-column-group", Slice<ui::Node*>(cols, table_widths.len));
    }
    ui::Node* tbody = ui::el(ui::Tag::TBody, "", Slice<ui::Node*>(kids, k))->data("slot", "table-body");
    ui::Node** table_parts = ui::alloc<ui::Node*>(2);
    u32 tp = 0;
    if (colgroup) table_parts[tp++] = colgroup;
    table_parts[tp++] = tbody;
    ui::Node* table_el = nullptr;
    if (table_all_widths && total_w > 0) {
      table_el = ui::el(ui::Tag::Table, "table-fixed border-collapse text-sm w-[var(--table-w)]",
                        Slice<ui::Node*>(table_parts, tp))
                     ->var("--table-w", ui::fmt("%dpx", total_w))
                     ->data("slot", "table");
    } else {
      table_el =
          ui::el(ui::Tag::Table, "w-full border-collapse text-sm", Slice<ui::Node*>(table_parts, tp))->data("slot", "table");
    }
    ui::Node* scroll_el =
        ui::div("min-w-0 flex-1 overflow-x-auto scrollbar-thin scrollbar-thumb-foreground/12 "
                "scrollbar-hover:scrollbar-thumb-foreground/25",
                table_el)
            ->data("slot", "table-scroll")
            ->on(ui::EventType::Scroll, [core](ui::Event&) {
              if (EditorCore* ec = core.ptr(); ec && ec->on_scroll) {
                Fn<void()> fn = ec->on_scroll;
                fn();
              }
            });
    const bool controls_enabled = editable && !c->view.composing && !c->modal_open;
    ui::Node* main_row = nullptr;
    if (editable) {
      ui::Node* add_col_btn =
          ui::el(ui::Tag::Button,
                 "ml-1 flex w-5 shrink-0 cursor-pointer items-center justify-center rounded-none border border-dashed "
                 "border-border/70 bg-transparent text-muted-foreground opacity-0 transition-opacity "
                 "group-hover/table:opacity-100 focus-visible:opacity-100 hover:bg-accent hover:text-foreground",
                 ui::icon("size-3", ui::icons::Plus))
              ->tab_index(-1)
              ->disabled(!controls_enabled)
              ->aria("label", "Add column")
              ->data("slot", "table-add-col")
              ->on(ui::EventType::PointerDown,
                   [](ui::Event& e) {
                     e.stop_propagation();
                     e.prevent_default();
                   })
              ->on_click([core, slot](ui::Event& e) {
                e.stop_propagation();
                if (EditorCore* ec = core.ptr()) editor_table_append_col(ec, slot);
              });
      main_row = ui::div("flex w-full items-stretch", scroll_el, add_col_btn);
    } else {
      main_row = ui::div("flex w-full items-stretch", scroll_el);
    }

    const bool menu_open = c->table_menu_slot == slot && controls_enabled;
    ui::Node* menu_node = ui::component(editor_table_menu,
                                        EditorTableMenuProps{.core = core,
                                                             .slot = slot,
                                                             .open_serial = menu_open ? (u32)c->changes : 0u,
                                                             .is_open = (u8)(menu_open ? 1 : 0),
                                                             .disabled = (u8)(controls_enabled ? 0 : 1)})
                              ->key(0x7461626C656D6E75ull);

    ui::Node** wrap_kids = ui::alloc<ui::Node*>(3 + marks);
    u32 wk = 0;
    wrap_kids[wk++] = main_row;
    if (editable) {
      ui::Node* add_row_btn =
          ui::el(ui::Tag::Button,
                 "mt-1 mr-6 flex h-5 cursor-pointer items-center justify-center rounded-none border border-dashed "
                 "border-border/70 bg-transparent text-muted-foreground opacity-0 transition-opacity "
                 "group-hover/table:opacity-100 focus-visible:opacity-100 hover:bg-accent hover:text-foreground",
                 ui::icon("size-3", ui::icons::Plus))
              ->tab_index(-1)
              ->disabled(!controls_enabled)
              ->aria("label", "Add row")
              ->data("slot", "table-add-row")
              ->on(ui::EventType::PointerDown,
                   [](ui::Event& e) {
                     e.stop_propagation();
                     e.prevent_default();
                   })
              ->on_click([core, slot](ui::Event& e) {
                e.stop_propagation();
                if (EditorCore* ec = core.ptr()) editor_table_append_row(ec, slot);
              });
      wrap_kids[wk++] = add_row_btn;
    }
    wrap_kids[wk++] = menu_node;
    (void)editor_mark_kids(core, c, slot, block, marks, wrap_kids, &wk);
    const Str wrap_cls = nested ? Str("group/table relative isolate my-2 flex w-full flex-col")
                                : Str("group/table relative isolate flex w-full flex-col");
    return ui::div(wrap_cls, Slice<ui::Node*>(wrap_kids, wk))->data("slot", "table-wrapper");
  }
  if (is_table_row) {
    const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
    const Str cls = marked ? Str("relative isolate border-b border-border")
                           : Str("border-b border-border");
    return ui::el(ui::Tag::Tr, cls, Slice<ui::Node*>(kids, k))->data("slot", "table-row");
  }
  if (is_table_header || is_table_cell) {
    const bool fixed_widths = (parent_flags & kChildTableFixed) != 0;
    const EditorMark* drawn = c->slots[slot].drawn.data;
    bool cell_selected = false;
    for (u32 i = 0; i < marks; ++i) {
      if (drawn[i].kind == EditorMarkKind::full) {
        cell_selected = true;
        break;
      }
    }
    if (editable) {
      // Placed before mark kids so pointer capture stays attached to the same Element during drag.
      kids[k++] = ui::div("absolute top-0 right-0 bottom-0 z-10 w-[6px] cursor-col-resize select-none "
                          "hover:bg-primary/40 active:bg-primary/60")
                      ->key(0x7461626C65726573ull)
                      ->data("slot", "table-col-resize")
                      ->aria("hidden", "true")
                      ->on(ui::EventType::PointerDown,
                           [core, slot](ui::Event& e) {
                             e.stop_propagation();
                             e.prevent_default();
                             if (EditorCore* ec = core.ptr()) editor_table_resize_begin(ec, slot, e);
                           })
                      ->on(ui::EventType::PointerMove,
                           [core](ui::Event& e) {
                             EditorCore* ec = core.ptr();
                             if (!ec || !ec->table_resize.active) return;
                             e.stop_propagation();
                             editor_table_resize_move(ec, e);
                           })
                      ->on(ui::EventType::PointerUp,
                           [core](ui::Event& e) {
                             EditorCore* ec = core.ptr();
                             if (!ec || !ec->table_resize.active) return;
                             e.stop_propagation();
                             editor_table_resize_end(ec, e, e.button == platform::MouseButton::Left);
                           })
                      ->on(ui::EventType::PointerCancel, [core](ui::Event& e) {
                        EditorCore* ec = core.ptr();
                        if (!ec || !ec->table_resize.active) return;
                        e.stop_propagation();
                        editor_table_resize_end(ec, e, false);
                      });
    }
    (void)editor_mark_kids(core, c, slot, block, marks, kids, &k);
    Str cls;
    if (is_table_header) {
      if (cell_selected) {
        cls = fixed_widths
                  ? Str("relative isolate min-w-[48px] px-4 py-2.5 text-left align-top text-sm font-semibold "
                        "text-foreground border-b-2 border-border ring-1 ring-inset ring-ring/50")
                  : Str("relative isolate min-w-[88px] px-4 py-2.5 text-left align-top text-sm font-semibold "
                        "text-foreground border-b-2 border-border ring-1 ring-inset ring-ring/50");
      } else {
        cls = fixed_widths
                  ? Str("relative isolate min-w-[48px] px-4 py-2.5 text-left align-top text-sm font-semibold "
                        "text-foreground border-b-2 border-border")
                  : Str("relative isolate min-w-[88px] px-4 py-2.5 text-left align-top text-sm font-semibold "
                        "text-foreground border-b-2 border-border");
      }
    } else {
      if (cell_selected) {
        cls = fixed_widths
                  ? Str("relative isolate min-w-[48px] px-4 py-2.5 text-left align-top text-sm text-foreground "
                        "border-b border-border ring-1 ring-inset ring-ring/50")
                  : Str("relative isolate min-w-[88px] px-4 py-2.5 text-left align-top text-sm text-foreground "
                        "border-b border-border ring-1 ring-inset ring-ring/50");
      } else {
        cls = fixed_widths
                  ? Str("relative isolate min-w-[48px] px-4 py-2.5 text-left align-top text-sm text-foreground "
                        "border-b border-border")
                  : Str("relative isolate min-w-[88px] px-4 py-2.5 text-left align-top text-sm text-foreground "
                        "border-b border-border");
      }
    }
    ui::Node* cell_el = ui::el(is_table_header ? ui::Tag::Th : ui::Tag::Td, cls, Slice<ui::Node*>(kids, k))
                            ->data("slot", is_table_header ? Str("table-header") : Str("table-cell"));
    if (cell_selected) cell_el->data("selected", "true");
    const i32 colspan = block->attr("colspan").int_or(1);
    const i32 rowspan = block->attr("rowspan").int_or(1);
    if (colspan > 1) cell_el->attr("colspan", ui::fmt("%d", colspan));
    if (rowspan > 1) cell_el->attr("rowspan", ui::fmt("%d", rowspan));
    return cell_el;
  }
  if (is_task_item) {
    Str cb_cls;
    if (editable) {
      cb_cls = task_checked
                   ? Str("mt-[6px] flex size-4 shrink-0 cursor-pointer items-center justify-center rounded-[2px] "
                         "border border-primary bg-primary text-primary-foreground")
                   : Str("mt-[6px] flex size-4 shrink-0 cursor-pointer items-center justify-center rounded-[2px] "
                         "border border-muted-foreground bg-background hover:border-foreground");
    } else {
      cb_cls = task_checked
                   ? Str("mt-[6px] flex size-4 shrink-0 cursor-default items-center justify-center rounded-[2px] "
                         "border border-primary/60 bg-primary/60 text-primary-foreground opacity-70")
                   : Str("mt-[6px] flex size-4 shrink-0 cursor-default items-center justify-center rounded-[2px] "
                         "border border-muted-foreground/60 bg-muted/40 opacity-70");
    }
    ui::Node* checkbox = ui::el(ui::Tag::Button, cb_cls,
                                task_checked ? ui::icon("size-3", ui::icons::Check) : nullptr)
                             ->tab_index(-1)
                             ->disabled(!editable)
                             ->role("checkbox")
                             ->aria("checked", task_checked ? Str("true") : Str("false"))
                             ->aria("disabled", editable ? Str("false") : Str("true"))
                             ->aria("label", task_checked ? Str("Mark task incomplete") : Str("Mark task complete"))
                             ->data("slot", "task-checkbox")
                             ->data("state", task_checked ? Str("checked") : Str("unchecked"))
                             ->on(ui::EventType::PointerDown,
                                  [](ui::Event& e) {
                                    e.stop_propagation();
                                    e.prevent_default();
                                  })
                             ->on_click([core, slot](ui::Event& e) {
                               e.stop_propagation();
                               if (EditorCore* ec = core.ptr()) editor_toggle_task(ec, slot);
                             });
    ui::Node* body = ui::div("min-w-0 flex-1 flex flex-col gap-1.5", Slice<ui::Node*>(kids, k))->data("slot", "task-body");
    ui::Node** ti_kids = ui::alloc<ui::Node*>(2 + marks);
    u32 tik = 0;
    ti_kids[tik++] = checkbox;
    ti_kids[tik++] = body;
    const bool marked = editor_mark_kids(core, c, slot, block, marks, ti_kids, &tik);
    return ui::el(ui::Tag::Li,
                  marked ? Str("relative isolate flex min-h-6 list-none items-start gap-2")
                         : Str("relative flex min-h-6 list-none items-start gap-2"),
                  Slice<ui::Node*>(ti_kids, tik))
        ->data("slot", "task-item")
        ->data("checked", task_checked ? Str("true") : Str("false"));
  }
  if (is_toggle) {
    ui::Node* chevron =
        ui::el(ui::Tag::Button,
               editable ? Str("flex size-5 shrink-0 cursor-pointer items-center justify-center rounded-none "
                              "text-muted-foreground hover:text-foreground")
                        : Str("flex size-5 shrink-0 cursor-default items-center justify-center rounded-none "
                              "text-muted-foreground/50"),
               ui::icon("size-4", toggle_open ? ui::icons::ChevronDown : ui::icons::ChevronRight))
            ->tab_index(-1)
            ->disabled(!editable)
            ->data("slot", "toggle-chevron")
            ->aria("label", toggle_open ? Str("Collapse toggle") : Str("Expand toggle"))
            ->aria("expanded", toggle_open ? Str("true") : Str("false"))
            ->aria("disabled", editable ? Str("false") : Str("true"))
            ->on(ui::EventType::PointerDown,
                 [](ui::Event& e) {
                   e.stop_propagation();
                   e.prevent_default();
                 })
            ->on_click([core, slot](ui::Event& e) {
              e.stop_propagation();
              if (EditorCore* ec = core.ptr()) editor_toggle_open(ec, slot);
            });
    ui::Node* summary_wrap = ui::div("min-w-0 flex-1", k > 0 ? kids[0] : nullptr);
    ui::Node* header =
        ui::div("flex w-full items-center gap-2 bg-muted/40 hover:bg-muted/70 px-4 py-3 text-sm font-semibold "
                "text-foreground transition-colors",
                chevron, summary_wrap)
            ->data("slot", "toggle-header");
    ui::Node** t_kids = ui::alloc<ui::Node*>(2 + marks);
    u32 tk = 0;
    t_kids[tk++] = header;
    if (toggle_open && k > 1) {
      t_kids[tk++] = ui::div("flex flex-col gap-1.5 px-4 pt-2 pb-4 text-sm text-foreground",
                             Slice<ui::Node*>(kids + 1, k - 1))
                         ->data("slot", "toggle-body");
    }
    const bool marked = editor_mark_kids(core, c, slot, block, marks, t_kids, &tk);
    Str cls;
    if (nested) {
      cls = marked ? Str("relative isolate my-1.5 min-h-6 overflow-hidden rounded-none border border-border")
                   : Str("my-1.5 min-h-6 overflow-hidden rounded-none border border-border");
    } else {
      cls = marked ? Str("relative isolate min-h-6 overflow-hidden rounded-none border border-border")
                   : Str("min-h-6 overflow-hidden rounded-none border border-border");
    }
    return ui::div(cls, Slice<ui::Node*>(t_kids, tk))
        ->data("slot", "toggle")
        ->data("open", toggle_open ? Str("true") : Str("false"));
  }
  if (is_callout) {
    const EditorCalloutLook look = editor_callout_look(block);
    const Str base_cls = ui::components::callout_classes(look.lib_variant);
    const Str icon_cls = ui::components::callout_icon_classes(look.lib_variant);
    const Str custom_icon = block->attr("icon").str();
    ui::Node* glyph = custom_icon.len()
                          ? ui::txt("text-sm leading-none", ui::str(custom_icon))
                          : ui::icon(ui::fmt("%.*s mt-0", (int)icon_cls.len(), icon_cls.ptr),
                                     ui::components::callout_default_icon(look.lib_variant));
    ui::Node* switcher =
        ui::el(ui::Tag::Button,
               editable ? Str("mt-0.5 flex size-5 shrink-0 cursor-pointer items-center justify-center rounded-none "
                              "bg-transparent outline-none focus-visible:ring-1 focus-visible:ring-ring")
                        : Str("mt-0.5 flex size-5 shrink-0 cursor-default items-center justify-center rounded-none "
                              "bg-transparent opacity-80"),
               glyph)
            ->tab_index(-1)
            ->disabled(!editable)
            ->data("slot", "callout-variant")
            ->aria("label", "Switch callout variant")
            ->aria("disabled", editable ? Str("false") : Str("true"))
            ->on(ui::EventType::PointerDown,
                 [](ui::Event& e) {
                   e.stop_propagation();
                   e.prevent_default();
                 })
            ->on_click([core, slot](ui::Event& e) {
              e.stop_propagation();
              if (EditorCore* ec = core.ptr()) editor_cycle_callout(ec, slot);
            });
    ui::Node* unwrap =
        ui::el(ui::Tag::Button,
               editable ? Str("mt-0.5 flex size-5 shrink-0 cursor-pointer items-center justify-center rounded-none "
                              "text-muted-foreground/60 opacity-0 transition-opacity group-hover/callout:opacity-100 "
                              "focus-visible:opacity-100 hover:bg-muted hover:text-foreground")
                        : Str("mt-0.5 flex size-5 shrink-0 cursor-default items-center justify-center rounded-none "
                              "text-muted-foreground/30 opacity-0"),
               ui::icon("size-3.5", ui::icons::X))
            ->tab_index(-1)
            ->disabled(!editable)
            ->data("slot", "callout-unwrap")
            ->aria("label", "Unwrap callout")
            ->aria("disabled", editable ? Str("false") : Str("true"))
            ->on(ui::EventType::PointerDown,
                 [](ui::Event& e) {
                   e.stop_propagation();
                   e.prevent_default();
                 })
            ->on_click([core, slot](ui::Event& e) {
              e.stop_propagation();
              if (EditorCore* ec = core.ptr()) editor_unwrap_callout(ec, slot);
            });
    ui::Node* body = ui::div("min-w-0 flex-1 flex flex-col gap-1.5 text-muted-foreground", Slice<ui::Node*>(kids, k))
                         ->data("slot", "callout-body");
    ui::Node** card_kids = ui::alloc<ui::Node*>(3 + marks);
    u32 ck = 0;
    card_kids[ck++] = switcher;
    card_kids[ck++] = body;
    card_kids[ck++] = unwrap;
    editor_mark_kids(core, c, slot, block, marks, card_kids, &ck);
    const Str cls = nested ? ui::fmt("group/callout relative isolate my-1.5 %.*s", (int)base_cls.len(), base_cls.ptr)
                           : ui::fmt("group/callout relative isolate %.*s", (int)base_cls.len(), base_cls.ptr);
    return ui::el(ui::Tag::Aside, cls, Slice<ui::Node*>(card_kids, ck))
        ->role("note")
        ->data("slot", "callout")
        ->data("variant", look.variant);
  }
  const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
  const bool follow = (parent_flags & kChildListFollow) != 0;
  if (is_bullet) {
    static constexpr Str kDepths[] = {"0", "1", "2"};
    const u8 d = min<u8>(list_depth, 2);
    return ui::el(ui::Tag::Ul, editor_bullet_list_classes(d, nested, follow, marked), Slice<ui::Node*>(kids, k))
        ->data("slot", "bullet-list")
        ->data("depth", kDepths[d]);
  }
  if (is_ordered) {
    static constexpr Str kDepths[] = {"0", "1", "2"};
    const u8 od = min<u8>(ordered_depth, 2);
    const i32 start = block->attr("start").int_or(1);
    const i64 max_num = max<i64>((i64)start + (i64)block->child_count() - 1, (i64)start);
    const u8 tier = (max_num >= 1000 || start <= -100) ? 3
                    : (max_num >= 100 || start <= -10) ? 2
                    : (max_num >= 10 || start < 0)     ? 1
                                                       : 0;
    ui::Node* ol =
        ui::el(ui::Tag::Ol, editor_ordered_list_classes(tier, od, nested, follow, marked), Slice<ui::Node*>(kids, k))
            ->data("slot", "ordered-list")
            ->data("depth", kDepths[od]);
    if (start != 1) ol->attr("start", ui::fmt("%d", start));
    return ol;
  }
  if (is_task_list) {
    Str cls;
    if (!nested) {
      cls = marked ? Str("relative isolate flex flex-col gap-1.5 list-none text-base leading-7 text-foreground")
                   : Str("flex flex-col gap-1.5 list-none text-base leading-7 text-foreground");
    } else if (follow) {
      cls = marked ? Str("relative isolate mt-1.5 flex flex-col gap-1.5 list-none text-base leading-7")
                   : Str("mt-1.5 flex flex-col gap-1.5 list-none text-base leading-7");
    } else {
      cls = marked ? Str("relative isolate flex flex-col gap-1.5 list-none text-base leading-7")
                   : Str("flex flex-col gap-1.5 list-none text-base leading-7");
    }
    return ui::el(ui::Tag::Ul, cls, Slice<ui::Node*>(kids, k))->data("slot", "task-list");
  }
  if (is_list_item) {
    Str cls;
    if (follow) {
      cls = marked ? Str("relative isolate mt-1.5 min-h-6") : Str("mt-1.5 min-h-6");
    } else {
      cls = marked ? Str("relative isolate min-h-6") : Str("min-h-6");
    }
    return ui::el(ui::Tag::Li, cls, Slice<ui::Node*>(kids, k))->data("slot", "list-item");
  }
  if (is_blockquote) {
    Str cls;
    if (nested) {
      cls = marked ? Str("relative isolate my-2 flex min-h-6 flex-col gap-1.5 rounded-r-[4px] border-l-[3px] "
                         "border-primary bg-muted py-2 px-4 text-muted-foreground")
                   : Str("my-2 flex min-h-6 flex-col gap-1.5 rounded-r-[4px] border-l-[3px] border-primary bg-muted "
                         "py-2 px-4 text-muted-foreground");
    } else {
      cls = marked ? Str("relative isolate flex min-h-6 flex-col gap-1.5 rounded-r-[4px] border-l-[3px] "
                         "border-primary bg-muted py-2 px-4 text-muted-foreground")
                   : Str("flex min-h-6 flex-col gap-1.5 rounded-r-[4px] border-l-[3px] border-primary bg-muted "
                         "py-2 px-4 text-muted-foreground");
    }
    return ui::el(ui::Tag::Blockquote, cls, Slice<ui::Node*>(kids, k))->data("slot", "blockquote");
  }
  return ui::div(marked ? Str("relative isolate min-h-6 pl-4 text-foreground")
                        : Str("min-h-6 pl-4 text-foreground"),
                 Slice<ui::Node*>(kids, k));
}

// Builds block (a top-level block or a nested one) and records it in its owner's slot.
inline ui::Node* editor_block_body(ui::Ref<EditorCore> core, EditorCore* c, u32 slot,
                                   const model::Node* block, i32 pos, bool nested = false, u8 child_flags = 0,
                                   u8 list_depth = 0, u8 ordered_depth = 0) {
  ++c->stats.blocks_rendered;
  if (const ui::Document* d = ui::document()) c->slots[slot].rendered_frame = d->frame;
  c->slots[slot].rendered_change = c->changes;
  const u32 uses = editor_palette_follow();
  ui::Node* n = nullptr;
  const u32 marks = editor_draw(c, slot, block);
  if (block->is_textblock()) {
    n = editor_textblock(core, c, slot, block, pos < 0 ? -1 : pos + 1, marks, nested, child_flags);
    c->slots[slot].shown.keys.clear();
  } else if (block->is_leaf()) {
    editor_set_has_code(c, slot, false);
    ui::Node** kids = ui::alloc<ui::Node*>(1 + marks);
    u32 k = 0;
    if (block->type->name == "horizontal_rule") {
      const bool framed = editor_framed(c->slots[slot].drawn.data, marks, -1) != nullptr;
      kids[k++] = ui::div(framed ? Str("h-px w-full border-t border-primary") : Str("h-px w-full border-t border-border"))
                      ->data("slot", "horizontal-rule-line")
                      ->aria("hidden", "true");
      const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
      Str cls;
      if (nested) {
        cls = framed ? Str("relative isolate my-2.5 flex items-center bg-(--iw-sel) py-1.5")
              : marked ? Str("relative isolate my-2.5 flex items-center py-1.5")
                       : Str("my-2.5 flex items-center py-1.5");
      } else {
        cls = framed ? Str("relative isolate flex items-center bg-(--iw-sel) py-1.5")
              : marked ? Str("relative isolate flex items-center py-1.5")
                       : Str("flex items-center py-1.5");
      }
      n = ui::div(cls, Slice<ui::Node*>(kids, k))->role("separator")->data("slot", "horizontal-rule");
      if (framed) n->data("selected", "true");
    } else if (block->type->name == "image") {
      const bool framed = editor_framed(c->slots[slot].drawn.data, marks, -1) != nullptr;
      const f32 preview_w = (c->image_resize.active && c->image_resize.slot == slot) ? c->image_resize.current_w : 0.0f;
      const EditorImageBlockProps ip = {
          .core = core,
          .slot = slot,
          .node = block,
          .doc_dir_rev = c->doc_dir_rev,
          .preview_w = preview_w,
          .selected = (u8)(framed ? 1 : 0),
          .editable = (u8)(c->view.editable ? 1 : 0),
          .controls_disabled = (u8)((c->view.composing || c->modal_open) ? 1 : 0),
      };
      kids[k++] = ui::component(editor_image_block, ip);
      const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
      const Str cls = nested ? (marked ? Str("relative isolate my-2") : Str("my-2"))
                             : (marked ? Str("relative isolate") : Str());
      n = ui::div(cls, Slice<ui::Node*>(kids, k));
    } else if (block->type->name == "attachment") {
      const bool framed = editor_framed(c->slots[slot].drawn.data, marks, -1) != nullptr;
      const EditorAttachmentBlockProps ap = {
          .core = core,
          .slot = slot,
          .node = block,
          .doc_dir_rev = c->doc_dir_rev,
          .selected = (u8)(framed ? 1 : 0),
          .controls_disabled = (u8)((c->view.composing || c->modal_open) ? 1 : 0),
      };
      kids[k++] = ui::component(editor_attachment_block, ap);
      const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
      const Str cls = nested ? (marked ? Str("relative isolate my-1.5") : Str("my-1.5"))
                             : (marked ? Str("relative isolate") : Str());
      n = ui::div(cls, Slice<ui::Node*>(kids, k));
    } else {
      kids[k++] = editor_chip(c, block, false, false);
      const bool marked = editor_mark_kids(core, c, slot, block, marks, kids, &k);
      n = ui::div(marked ? Str("relative isolate min-h-6") : Str("min-h-6"), Slice<ui::Node*>(kids, k));
    }
    c->slots[slot].shown.keys.clear();
  } else {
    editor_set_has_code(c, slot, false);
    n = editor_container(core, c, slot, block, pos, marks, nested, child_flags, list_depth, ordered_depth);
  }
  // A range covering the whole block draws its chips (its own, or its descendants') in the
  // selection's color, as covered chips (editor_chip). Under a plugin's color (editor_hooks.h) they
  // let the block's overlay show through.
  const EditorMark* drawn = c->slots[slot].drawn.data;
  for (u32 i = 0; i < marks; ++i) {
    if (drawn[i].kind != EditorMarkKind::full) continue;
    const Str fill = drawn[i].look ? Str("transparent") : Str("var(--iw-sel)");
    n->var("--iw-chip", fill)
        ->var("--iw-mention-bg", fill)
        ->var("--iw-page-link-bg", fill)
        ->var("--iw-chip-ring", "var(--selection-foreground)");
    break;
  }
  EditorShown& shown = c->slots[slot].shown;
  if (shown.node.get() != block) {
    shown.node = model::NodeRef(block);  // first: the old node goes while its schema is held
    shown.schema = model::SchemaRef(block->type->schema);
    editor_set_opaque(c, slot, editor_opaque(block));
  }
  editor_palette_watch(uses);
  return n;
}

inline ui::Node* editor_block_child(const EditorChildProps& p) {
  const ui::StateHandle<u32> tick = ui::use_state<u32>(0);
  const ui::Ref<ui::Element*> element = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<ui::Element*> text_element = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<EditorCore> core = p.core;
  const u64 key = p.key;
  ui::use_layout_effect([core, tick, key] {
    return [core, tick, key] {
      if (EditorCore* c = core.ptr()) editor_unregister(c, key, tick);
    };
  });
  EditorCore* c = core.ptr();
  if (!c || !p.node) return ui::div("min-h-6");
  EditorViewScope scope(c);
  const u32 slot = editor_register(c, key, p.parent, kEditorNoRow, tick, element, text_element);
  return editor_block_body(core, c, slot, p.node, p.pos, true, p.flags, p.list_depth, p.ordered_depth)->ref(element);
}

struct EditorRowProps {
  static constexpr bool memo_equal_keeps_references = true;
  ui::Ref<EditorCore> core;
  u64 key = 0;
  u32 index = 0;  // at mount: the row's slot follows later shifts
  // The index is left out: a row that an edit above shifted keeps its render.
  bool operator==(const EditorRowProps& o) const {
    return core.index == o.core.index && core.gen == o.core.gen && key == o.key;
  }
};

inline ui::Node* editor_block_row(const EditorRowProps& p) {
  const ui::StateHandle<u32> tick = ui::use_state<u32>(0);
  const ui::Ref<ui::Element*> element = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<ui::Element*> text_element = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<EditorCore> core = p.core;
  const u64 key = p.key;
  ui::use_layout_effect([core, tick, key] {
    return [core, tick, key] {
      if (EditorCore* c = core.ptr()) editor_unregister(c, key, tick);
    };
  });
  EditorCore* c = core.ptr();
  if (!c) return ui::div("min-h-6");
  EditorViewScope scope(c);
  const u32 slot = editor_register(c, key, kEditorNoSlot, p.index, tick, element, text_element);
  ++c->stats.rows_rendered;
  const u32 index = c->slots[slot].index;
  const model::EditorState* st = c->view.state.get();
  if (!st || index == kEditorNoRow || index >= (u32)st->doc->child_count()) {
    editor_drop_drawn(c, c->slots[slot]);
    editor_set_has_code(c, slot, false);
    return ui::div("min-h-6")->ref(element);
  }
  const model::Node* block = st->doc->child((i32)index);
  const i32 pos = c->preedit.active && c->preedit.key == key ? st->doc->content().offset_at((i32)index) : -1;
  ui::Node* body = editor_block_body(core, c, slot, block, pos, false)->ref(element);
  const Str spacing = editor_row_spacing(block, index == 0);
  return spacing.empty() ? body : ui::div(spacing, body);
}

struct EditorViewComponentProps {
  ui::Ref<EditorCore> core;
  Str classes;
  Str label;
  Fn<void()> on_scroll;
  Fn<void()> on_hover_change;
  Fn<void(bool)> on_doc_change;
  Fn<void()> on_interaction_change;
  Fn<void()> on_placed;
  Fn<void(ui::Event&)> on_context_menu;
  Fn<bool(Str)> on_copy_code;
  Str doc_dir;
  Fn<void(Str)> on_open_attachment;
  Fn<void(Str)> on_reveal_attachment;
  ui::Site site;
  f64 caret_blink_ms = 0;
  f64 caret_blink_stop_ms = 0;
  f32 caret_width = 1;
  u8 editable = 1;
  u8 modal_open = 0;
  EditorPlaceholder placeholder;
};

// A press inside the view focuses the list's scroll container (it takes the focus on a press, to
// scroll with keys): the root takes it over, so the textbox has the focus, the caret shows and
// keys come to the root.
inline void editor_focus_in(const ui::Ref<EditorCore>& core, ui::Event& e) {
  EditorCore* c = core.ptr();
  ui::Element* root = c && c->ui ? c->root.get() : nullptr;
  if (!root || !e.target || e.target != c->layout.scroller()) return;
  ui::Document* doc = c->ui->document();
  ui::focus(doc, root, doc->focus_visible);
}

// use_ime's caret_rect, in the root's box (the root does not scroll, its list does): while a
// preedit shows, the caret at the input method's caret in it, else the head's (caret_box). Empty
// while its row is not mounted: the input method then uses the view's left edge.
inline Rect editor_ime_rect(EditorCore* c) {
  const bool pre = c->preedit.active;
  const u32 slot = pre ? c->ime_slot : c->head_slot;
  if (slot == kEditorNoSlot) return {};
  const EditorMark& m = pre ? c->ime_mark : c->head_mark;
  return editor_in_view(c, slot, {m.x0, m.y0, m.x0, m.y1}, m.gap);
}

// Input methods compose in the root while it has the focus (the root binds its ref only while the
// view owns the editor), off while the view is read-only.
inline ui::ImeOptions editor_ime_options(const ui::Ref<EditorCore>& core, bool editable) {
  return {.disabled = !editable,
          .caret_rect =
              [core] {
                EditorCore* c = core.ptr();
                return c ? editor_ime_rect(c) : Rect{};
              },
          .on_composition_start =
              [core] {
                if (EditorCore* c = core.ptr()) editor_compose(c, {}, 0);
              },
          .on_composition_change =
              [core](const ui::Preedit& pre) {
                if (EditorCore* c = core.ptr()) editor_compose(c, pre.text, pre.caret);
              },
          .on_composition_commit =
              [core](Str text) {
                if (EditorCore* c = core.ptr()) editor_compose_end(c, text);
              },
          .on_composition_cancel =
              [core] {
                if (EditorCore* c = core.ptr()) editor_compose_end(c, {});
              }};
}

// Takes the view's placeholder props: on a change the mounted owners render again (a block keeps
// its placeholder's look until it renders). The text is copied only when it changed.
inline void editor_set_placeholder(EditorCore* c, const EditorPlaceholder& p) {
  const bool on = (!p.text.empty() || p.block_text || p.current_block_text) && (c->view.editable || !p.only_editable);
  if (on == c->placeholder_on &&
      (!on || (p.block_text == c->placeholder_block && p.current_block_text == c->placeholder_current_block &&
               p.only_current == c->placeholder_current && p.text == c->placeholder_text.str())))
    return;
  const bool was = c->placeholder_on;
  c->placeholder_on = on;
  c->placeholder_block = p.block_text;
  c->placeholder_current_block = p.current_block_text;
  c->placeholder_current = p.only_current;
  if (p.text != c->placeholder_text.str()) {
    c->placeholder_text.clear();
    c->placeholder_text.append(p.text);
  }
  if (on || was)
    for (const EditorBlockSlot& s : c->slots)
      if (s.live) editor_tick(s.tick);
}

inline ui::Node* editor_view_component(const EditorViewComponentProps& p) {
  const ui::VirtualListHandle layout = ui::use_virtual_list();
  const ui::StateHandle<u64> structure = ui::use_state<u64>(0);
  const ui::Ref<u8> owner = ui::use_ref<u8>(0);
  const ui::Ref<ui::Element*> root = ui::use_ref<ui::Element*>(nullptr);
  const ui::Ref<EditorCore> core = p.core;
  const ui::Site site = p.site;
  const ui::Ime ime = ui::use_ime(root, editor_ime_options(core, p.editable != 0), site);
  ui::use_layout_effect([core, owner, site] {
    EditorCore* c = core.ptr();
    if (c && !editor_owns(c, owner) && c->owner.ptr())
      editor_misuse(site, "render editor_view once per handle; this view stays empty until the other unmounts",
                    "an editor already shows in another view");
    return [core, owner] {
      EditorCore* c = core.ptr();
      if (!c || !editor_owns(c, owner)) return;
      if (c->ui) c->ui->clear_timer(c->blink_timer);
      c->blink_timer = {};
      c->blink_armed = false;
      if (c->ui && c->drag.armed) c->ui->clear_timer(c->drag.timer);
      c->drag = {};
      c->table_resize = {};
      c->table_menu_slot = kEditorNoSlot;
      c->image_resize = {};
      c->focused = false;
      c->ui = nullptr;
      c->root = {};
      c->ime = {};
      c->on_scroll = {};
      c->on_hover_change = {};
      c->on_doc_change = {};
      c->on_interaction_change = {};
      c->on_placed = {};
      c->on_context_menu = {};
      c->on_copy_code = {};
      c->on_open_attachment = {};
      c->on_reveal_attachment = {};
      c->hover = {};
      // An unmount cuts a composition short without its callbacks: its preedit goes.
      if (c->view.composing) {
        c->view.composing = false;
        c->preedit.active = false;
        editor_drop_preedit_marks(c->preedit);
        ++c->preedit.serial;
      }
      c->owner = {};
      c->layout = {};
      c->structure = {};
      editor_ring_clear(c);
      c->page.active = false;
      editor_clear_slots(c);
      if (c->waiting.alive()) c->waiting.update([](u64& v) { ++v; });
      c->waiting = {};
    };
  });
  EditorCore* c = core.ptr();
  // The marks follow the view's width: rows wrap again, and the placer moves their rects (an owner
  // whose rect count changes renders again). The view owns the editor after this render when it
  // does now or no view does.
  const bool owns = c && (editor_owns(c, owner) || !c->owner.ptr());
  ui::use_layout_effect(
      [core, root] {
        EditorCore* c = core.ptr();
        ui::Element* el = root.get();
        if (!c || !el || c->root.get() != el) return;
        c->observed_width = el->rect.x1 - el->rect.x0;
        ui::layout_observe(el, [core](ui::Element* e) {
          EditorCore* c = core.ptr();
          if (!c || c->root.get() != e || e->rect.x1 - e->rect.x0 == c->observed_width) return;
          c->observed_width = e->rect.x1 - e->rect.x0;
          editor_tick(c->placer);
        });
      },
      owns);
  if (!c) return ui::div(p.classes);
  if (!editor_owns(c, owner)) {
    if (c->owner.ptr()) {
      c->waiting = structure;
      return ui::div(p.classes);
    }
    c->owner = owner;
    c->layout = layout;
    c->structure = structure;
    editor_clear_slots(c);
  }
  const bool was_editable = c->view.editable;
  const bool was_modal = c->modal_open;
  c->view.editable = p.editable != 0;
  c->modal_open = p.modal_open != 0;
  if (!c->view.editable || c->modal_open) {
    if (c->table_resize.active) editor_table_resize_cancel(c);
    if (c->table_menu_slot != kEditorNoSlot) c->table_menu_slot = kEditorNoSlot;
    if (c->image_resize.active) editor_image_resize_cancel(c);
  }
  if (was_editable != c->view.editable || was_modal != c->modal_open) {
    for (u32 i = 0; i < c->slots.len; ++i)
      if (c->slots[i].live) editor_tick(c->slots[i].tick);
  }
  if (c->doc_dir.str() != p.doc_dir) {
    c->doc_dir.clear();
    c->doc_dir.append(p.doc_dir);
    ++c->doc_dir_rev;
    editor_tick_media(c);
  }
  editor_set_placeholder(c, p.placeholder);
  // A view turning read-only leaves out the edit-only plugins' hooks: the marks they colored change.
  if (editor_collect_hooks(c, site)) editor_tick(c->placer);
  c->ui = &ui::current_ui();
  c->root = root;
  c->ime = ime;
  c->on_scroll = p.on_scroll;
  c->on_hover_change = p.on_hover_change;
  c->on_doc_change = p.on_doc_change;
  c->on_interaction_change = p.on_interaction_change;
  c->on_placed = p.on_placed;
  c->on_context_menu = p.on_context_menu;
  c->on_copy_code = p.on_copy_code;
  c->on_open_attachment = p.on_open_attachment;
  c->on_reveal_attachment = p.on_reveal_attachment;
  c->blink_ms = p.caret_blink_ms;
  c->blink_stop_ms = p.caret_blink_stop_ms;
  c->caret_width = p.caret_width;
  // A theme change renders the view again, and through kEditorPaletteRows the blocks that drew a
  // palette color (editor_palette_watch).
  (void)ui::use_theme();
  const ui::Document* d = ui::document();
  const u32 rows = d ? (u32)d->palette[0] | (u32)d->palette[1] << 16 : kEditorPaletteRows.fallback;
  ui::Node* list = block_viewport(
      layout, c->keys.len,
      [core](u32 i) -> u64 {
        EditorCore* c = core.ptr();
        return c && i < c->keys.len ? c->keys[i] : (1ull << 63) | i;
      },
      [core](u32 i) -> ui::Node* {
        EditorCore* c = core.ptr();
        const u64 key = c && i < c->keys.len ? c->keys[i] : (1ull << 63) | i;
        return ui::component(editor_block_row, EditorRowProps{.core = core, .key = key, .index = i});
      },
      0, "h-full scrollbar-thin scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25",
      p.on_scroll);
  const EditorPlacerProps placer{.core = core, .caret_width = p.caret_width, .reserved = 0};
  // The selection's color (--iw-sel) is the theme's while the view has the focus, muted otherwise:
  // a focus change restyles the selection and renders no block. Chips read --iw-chip and
  // --iw-chip-ring, which a block a range covers whole sets to the selection's (editor_block_body).
  // Presses are the view's: the window's text selection (select-text regions) stays out of it.
  const Str classes = ui::fmt("%.*s cursor-text select-none [--iw-sel:var(--muted)] focus-within:[--iw-sel:var(--selection)] "
                              "[--iw-chip:var(--accent)] [--iw-chip-ring:transparent]",
                              (int)p.classes.len(), p.classes.ptr);
  return ui::div(classes, ui::provide(kEditorPaletteRows, rows, list), ui::component(editor_placer, placer))
      ->var("--iw-mention-bg", "color-mix(in srgb, var(--primary) 15%, transparent)")
      ->var("--iw-page-link-bg", "color-mix(in srgb, var(--primary) 10%, transparent)")
      ->ref(root)
      ->tab_index(0)
      ->role("textbox")
      ->aria("label", ui::str(p.label))
      ->aria("multiline", "true")
      ->aria("readonly", p.editable ? Str("false") : Str("true"))
      ->on_focus([core] {
        if (EditorCore* c = core.ptr()) editor_focus(c, true);
      })
      ->on_blur([core] {
        if (EditorCore* c = core.ptr()) editor_focus(c, false);
      })
      ->on(ui::EventType::FocusIn, [core](ui::Event& e) { editor_focus_in(core, e); })
      ->on(ui::EventType::KeyDown, [core](ui::Event& e) { editor_key_down(core, e); }, true)
      ->on(ui::EventType::KeyUp, [core](ui::Event& e) { editor_key_up(core, e); }, true)
      ->on(ui::EventType::Text, [core](ui::Event& e) { editor_text(core, e); }, true)
      ->on(ui::EventType::PointerDown,
           [core](ui::Event& e) {
             if (EditorCore* c = core.ptr()) editor_press(c, e);
           })
      ->on(ui::EventType::PointerMove,
           [core](ui::Event& e) {
             if (EditorCore* c = core.ptr()) {
               if (c->drag.active) editor_drag_move(c, e);
               else editor_hover_move(c, e);
             }
           })
      ->on(ui::EventType::PointerLeave,
           [core](ui::Event&) {
             if (EditorCore* c = core.ptr()) editor_hover_clear(c);
           })
      ->on(ui::EventType::PointerUp,
           [core](ui::Event& e) {
             EditorCore* c = core.ptr();
             if (c && c->drag.active && e.pointer.id == c->drag.pointer && e.button == platform::MouseButton::Left)
               editor_drag_end(c);
           })
      // The root's capture was released or moved, or the window lost it (a cancel of a press inside
      // the view, which the root's capture replaced, bubbles here too).
      ->on(ui::EventType::PointerCancel, [core](ui::Event& e) {
        EditorCore* c = core.ptr();
        if (c && e.target == c->root.get() && e.pointer.id == c->drag.pointer) editor_drag_end(c);
      })
      ->on(ui::EventType::ContextMenu, [core](ui::Event& e) {
        EditorCore* c = core.ptr();
        if (!c || !c->on_context_menu) return;
        if (e.target && e.target->text_field() != nullptr) return;
        Fn<void(ui::Event&)> fn = c->on_context_menu;
        fn(e);
      });
}

}  // namespace detail

// Misuse reports so far (every build) and the last one's text.
inline u32 editor_misuse_count() { return detail::g_editor_misuses; }
inline Str editor_last_misuse() { return cstr(detail::g_editor_misuse_text); }

// An editor made by use_editor. Trivially copyable: capture it in callbacks. It lives as long as
// the component that called use_editor; a call on a handle without an editor (default, or its
// component unmounted) is a misuse that does nothing.
struct EditorHandle {
  ui::Ref<detail::EditorCore> core;

  bool alive() const { return core.ptr() != nullptr; }
  // The current state (null without an editor).
  model::StateRef state(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "state");
    return c ? c->view.state : model::StateRef();
  }
  //   const u64 before = ed.stats().rows_rendered;  // ... type a character: one row more
  EditorStats stats(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "stats");
    return c ? c->stats : EditorStats{};
  }
  // The view commands take (run_command(cmd, *ed.state(), nullptr, ed.view())).
  model::ViewLike* view(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "view");
    return c ? &c->view : nullptr;
  }
  // Applies tr (built from state()->tr()) and re-renders the rows it changed. False when filtered.
  //   model::Transaction tr = ed.state()->tr();
  //   tr.insert_text("Hello");
  //   ed.dispatch(tr);
  bool dispatch(model::Transaction& tr, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "dispatch");
    return c && detail::editor_dispatch(c, tr, site);
  }
  // Runs a command against the state: ed.run(model::undo()).
  bool run(const model::Command& command, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "run");
    if (!c || !c->view.state) return false;
    const model::StateRef keep = c->view.state;
    const ui::Ref<detail::EditorCore> ref = core;
    const model::DispatchFn dispatch = [ref, site](model::Transaction& tr) {
      if (detail::EditorCore* c = ref.ptr()) detail::editor_dispatch(c, tr, site);
    };
    detail::EditorModelScope scope(c);
    return model::run_command(command, *keep, &dispatch, &c->view);
  }
  // Replaces the state (a loaded document, a reconfigured state). Rows whose top-level block is
  // the same node keep their render; the preedit is dropped. Input waiting for the layout is
  // dropped with another document (it was typed for the old one) and replays over the same one.
  // From the handler of a key that waited and replays, only the input before that key is dropped:
  // the page's Ctrl+N waiting behind Down opens a new note, and "a" typed after it goes there.
  //   ed.set_state(model::state_create({.doc = loaded.get(), .plugins = plugins}));
  void set_state(model::StateRef state, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "set_state");
    if (!c) return;
    if (!state) {
      detail::editor_misuse(site, "pass a state from model::state_create or EditorState::apply", "set_state got no state");
      return;
    }
    detail::EditorViewScope scope(c);
    clear_preedit(site);
    detail::editor_tick(c->placer);
    detail::editor_drop_preedit_marks(c->preedit);  // also with no composition: the old schema must be free to go
    if (!c->view.state) {
      detail::editor_install(c, move(state));
      detail::editor_collect_hooks(c, site);
      return;
    }
    const model::StateRef old = c->view.state;
    c->view.state = move(state);
    ++c->changes;
    if (old->doc.get() != c->view.state->doc.get()) {
      ++c->doc_changes;
      detail::editor_hover_clear(c);
      if (c->table_resize.active) detail::editor_table_resize_cancel(c);
      if (c->table_menu_slot != detail::kEditorNoSlot) detail::editor_set_table_menu(c, c->table_menu_slot, false);
      if (c->image_resize.active) detail::editor_image_resize_cancel(c);
      // During a replay the input before ring_next replayed already, and the rest goes on into
      // the new document (editor_replay).
      if (!c->replaying) detail::editor_ring_clear(c);
      c->page.active = false;
      // Positions waiting for their owners cannot follow another document: every owner renders.
      if (c->deco_waiting.len) {
        c->deco_waiting.clear();
        for (const detail::EditorBlockSlot& s : c->slots)
          if (s.live) detail::editor_tick(s.tick);
      }
    }
    c->head_upstream = c->goal_set = c->pred_set = c->goal_next_set = false;
    detail::editor_sync(c, old->doc.get(), c->view.state->doc.get());
    const u64 hooks = c->deco_serial;
    detail::editor_collect_hooks(c, site);
    // The same hooks: the changed hooks list the blocks this state changed the runs of.
    if (c->deco_serial == hooks && c->decorations.len) detail::editor_deco_changed(c, *old, *c->view.state);
    detail::editor_notify_doc_change(c, true);
  }
  // Where model position pos renders. False between blocks; bias > 0 snaps a position inside a
  // character or an inline node forward, else back. Positions outside the document are a misuse.
  //   "Ask @Dana about it" in the first paragraph: point_at(5) is {0, 0, 0, 4}, point_at(6) {0, 0, 1, 0}.
  bool point_at(i32 pos, EditorPoint* out, i32 bias = 0, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "point_at");
    if (!c || !c->view.state) return false;
    const i32 size = c->view.state->doc->content_size();
    if (pos < 0 || pos > size) {
      detail::editor_misuse(site, "pass a position inside the document (0 to state()->doc->content_size())",
                            "point_at got position %d outside [0, %d]", pos, size);
      return false;
    }
    return detail::editor_point_at(c, pos, bias, out);
  }
  // The model position of a rendered place. Points past their block, textblock, segment or a
  // character's start are a misuse.
  bool pos_at(const EditorPoint& point, i32* out, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "pos_at");
    if (!c || !c->view.state) return false;
    const u32 blocks = (u32)c->view.state->doc->child_count();
    if (point.block >= blocks) {
      detail::editor_misuse(site, "use a point from point_at for the current state", "pos_at got block %u of %u", point.block,
                            blocks);
      return false;
    }
    i32 start = 0;
    const model::Node* textblock = detail::editor_textblock_at(c, point.block, point.textblock, &start);
    if (!textblock) {
      detail::editor_misuse(site, "use a point from point_at for the current state",
                            "pos_at got textblock %u, where no textblock of block %u starts", point.textblock, point.block);
      return false;
    }
    detail::EditorSegmentFind f{.want = point.segment, .byte = point.byte};
    if (!detail::editor_find_segment(c, textblock, start, f)) {
      detail::editor_misuse(site, "use a point from point_at for the current state",
                            "pos_at got segment %u of a textblock with %u", point.segment, f.segments);
      return false;
    }
    if (f.pos < 0) {
      detail::editor_misuse(site, "use a point from point_at for the current state",
                            "pos_at got byte %u past the end of segment %u (%u bytes)", point.byte, point.segment, f.len);
      return false;
    }
    if (f.mid_char) {
      detail::editor_misuse(site, "point at the first byte of a character", "pos_at got byte %u inside a character",
                            point.byte);
      return false;
    }
    *out = f.pos;
    return true;
  }
  // How far the view scrolled (see Scrolling at the top): the content's y at the view's top edge,
  // logical px; 0 at the top and while no view shows the editor. A field read.
  f64 scroll_offset(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "scroll_offset");
    return c ? c->layout.scroll_offset() : 0;
  }
  // The largest scroll_offset(): the content's height minus the view's, 0 when it all shows. A
  // block near the end cannot reach the top: in 10,002 paragraphs of 24.5 px in a 480 px view,
  // scroll_to_block(9992) stops here with block 9,992 at y 235 in the view (480 - 10 x 24.5).
  // A field read.
  f64 scroll_max(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "scroll_max");
    return c ? c->layout.scroll_max() : 0;
  }
  // Where top-level block index starts in the view's content (logical px), for index 0 to the
  // block count: block_top(count) is the last block's end. A heading nested in another block has
  // its top-level block's top: "> ## Note" as block 7 is at block_top(7). Blocks not rendered yet
  // count detail::kBlockEstimate (32 px), so does every block while no view shows the editor
  // (block_top(5) is 160 then), and the tops below them move as they render. A sum over the
  // blocks above (O(log n + 64)), no allocation. An index past the count is a misuse that returns
  // the end: block_top(110) after a 120-block document lost 20 blocks is block_top(100).
  f64 block_top(u32 index, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "block_top");
    if (!c) return 0;
    const u32 n = c->keys.len;
    if (index > n) {
      detail::editor_misuse(site, "pass a top-level block index up to state()->doc->child_count(), the end",
                            "block_top got block %u of %u", index, n);
      index = n;
    }
    const ui::VirtualListHandle& l = c->layout;
    // A view that has not rendered its list yet (or none) has no heights: every block's estimate.
    if (!l.alive() || l.count() != n) return (f64)index * detail::kBlockEstimate;
    return l.row_offset(index);
  }
  // Scrolls top-level block index into the view. Start puts its top at the view's top edge, as far
  // as the view scrolls (block 0 shows the content's top, a block near the end stops at
  // scroll_max()); Center, End and Nearest as ui::ScrollAlign says. scroll_offset() has the new
  // offset at once, from the estimates; the frame measures the rows it shows and aligns the block
  // again. Block 5,000 of 10,002 paragraphs: 159,700 at once, 159,625 after the frame measured the
  // 10 rows above it (24.5 px, not 32). on_scroll follows each move a frame later (twice here),
  // nothing for a call that moves nothing. Nothing happens while no view shows the editor; an index
  // past the last block is a misuse that does nothing. Cost: an O(log n) search for the block's
  // top, then the frame renders the rows coming into view.
  //   ed.scroll_to_block(12);  // an outline's entry: heading block 12 at the top
  void scroll_to_block(u32 index, ui::ScrollAlign align = ui::ScrollAlign::Start, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "scroll_to_block");
    if (!c) return;
    const u32 n = c->keys.len;
    if (index >= n) {
      detail::editor_misuse(site, "pass a top-level block index below state()->doc->child_count()",
                            "scroll_to_block got block %u of %u", index, n);
      return;
    }
    c->layout.scroll_to_index(index, align);
  }
  // Composition seam: shows text (uncommitted input method text) in place of [from, to), which
  // must lie inside one textblock, outside chips and on character boundaries, the caret at its end.
  // It moves with later transactions and is dropped when its range stops fitting. The document
  // does not change. The view composes on its own (use_ime on its root: the preedit replaces the
  // selection, and the commit goes in as typed text); this seam is for text from elsewhere.
  //   ed.set_preedit(sel.from(), sel.to(), "ni");  // ... ed.clear_preedit(); then commit the text
  bool set_preedit(i32 from, i32 to, Str text, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "set_preedit");
    if (!c || !c->view.state) return false;
    u32 block = 0;
    const char* why = nullptr;
    if (!detail::editor_preedit_check(c->view.state->doc.get(), from, to, &block, &why)) {
      detail::editor_misuse(site, "pass a range inside one textblock, outside chips and on character boundaries",
                            "set_preedit [%d, %d) %s", from, to, why);
      return false;
    }
    detail::editor_show_preedit(c, from, to, c->keys[block], text, (u32)text.len());
    return true;
  }
  void clear_preedit(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "clear_preedit");
    if (c) detail::editor_hide_preedit(c);
  }
  // Commits any active input-method composition before resolving positions or mutating state.
  void commit_ime(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "commit_ime");
    if (c) c->ime.commit();
  }
  // Copies the currently hovered link or page-link chip info (false when nothing is hovered).
  bool hover(EditorHover* out, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "hover");
    if (!c || !out) return false;
    out->kind = c->hover.kind;
    out->from = c->hover.from;
    out->to = c->hover.to;
    out->rect = c->hover.rect;
    out->value.clear();
    out->value.append(c->hover.value.str());
    return out->kind != EditorHoverKind::None;
  }
  void clear_hover() const {
    if (detail::EditorCore* c = core.ptr()) detail::editor_hover_clear(c);
  }
  // True when local (in the textblock owner's box at model position pos) lies inside a link's
  // rendered glyph rects. Populates the link's document range and href.
  bool link_at_local(i32 pos, V2 local, i32* out_from, i32* out_to, String* out_href,
                     ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "link_at_local");
    return c && detail::editor_link_at_local(c, pos, local, out_from, out_to, out_href);
  }
  // Where the caret shows, in the view's box (logical px, as of the latest layout): one line box
  // tall and caret_width wide; on a range (or a chip's node selection), where it would show at the
  // head; a gap cursor's bar; with a preedit over the head, at the input method's caret in it.
  // Empty while the head's block is not mounted (scrolled away) and while the head is between
  // blocks otherwise (a block's node selection).
  //   const Rect caret = ed.caret_box();  // a popup's anchor: (caret.x0, caret.y1)
  Rect caret_box(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "caret_box");
    if (!c || c->head_slot == detail::kEditorNoSlot) return {};
    const detail::EditorMark& m = c->head_mark;
    return detail::editor_in_view(c, c->head_slot, {m.x0, m.y0, m.x1, m.y1}, m.gap);
  }
  // Where a caret at model position pos would show, in the view's box (logical px, as of the
  // latest layout). Empty between blocks and while pos's block is not mounted; positions outside
  // the document are a misuse.
  //   "Ask @Dana about it" in the first paragraph: coords_at_pos(6).x0 is the chip's right edge.
  Rect coords_at_pos(i32 pos, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "coords_at_pos");
    if (!c || !c->view.state) return {};
    const i32 size = c->view.state->doc->content_size();
    if (pos < 0 || pos > size) {
      detail::editor_misuse(site, "pass a position inside the document (0 to state()->doc->content_size())",
                            "coords_at_pos got position %d outside [0, %d]", pos, size);
      return {};
    }
    i32 start = 0;
    const u32 slot = detail::editor_owner_at(c, pos, &start);
    detail::EditorMark m;
    if (slot == detail::kEditorNoSlot || !detail::editor_caret_rect(c, slot, start, pos, false, &m)) return {};
    return detail::editor_in_view(c, slot, {m.x0, m.y0, m.x1, m.y1});
  }
  // Overflow clip box for the textblock owner at model position pos, in the view's box (logical px,
  // same coordinate space as coords_at_pos). Empty when pos's block is not mounted.
  Rect clip_at_pos(i32 pos, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "clip_at_pos");
    if (!c || !c->view.state) return {};
    const i32 size = c->view.state->doc->content_size();
    if (pos < 0 || pos > size) return {};
    i32 start = 0;
    const u32 slot = detail::editor_owner_at(c, pos, &start);
    if (slot == detail::kEditorNoSlot) return {};
    return detail::editor_clip_in_view(c, slot);
  }
  // True when an IME composition is active in the block owning model position pos.
  bool composing_at(i32 pos, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "composing_at");
    if (!c || !c->preedit.active || !c->view.state) return false;
    const i32 size = c->view.state->doc->content_size();
    if (pos < 0 || pos > size) return false;
    i32 start = 0;
    const u32 slot = detail::editor_owner_at(c, pos, &start);
    return slot != detail::kEditorNoSlot && detail::editor_slot_composing(c, slot);
  }
  bool is_dragging(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "is_dragging");
    return c && c->drag.active;
  }
  bool is_resizing(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "is_resizing");
    return c && (c->table_resize.active || c->image_resize.active);
  }
  bool is_composing(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "is_composing");
    return c && c->view.composing;
  }
  // Bounding box of the visible selection in the view's box (logical px), or empty if collapsed / scrolled out.
  Rect selection_bounds(ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "selection_bounds");
    return c ? detail::editor_selection_bounds(c) : Rect{};
  }
  // The position a press at p (in the view's box, logical px, as caret_box gives) would put the
  // caret at, or the chip or block atom it would select: the stop nearest p on the visual line
  // nearest it, in the row at its height (a point below the last row counts on the last line). -1
  // outside the view's box and while an edit waits for its layout; points that are not finite are a
  // misuse.
  //   "Ask @Dana about it" in the first paragraph: pos_at_point({400, 12}), right of its end, is 15.
  i32 pos_at_point(V2 p, ui::Site site = ui::Site()) const {
    detail::EditorCore* c = live(site, "pos_at_point");
    if (!c) return -1;
    if (!__builtin_isfinite(p.x) || !__builtin_isfinite(p.y)) {
      detail::editor_misuse(site, "pass a point in the view's box (logical px, as caret_box gives)",
                            "pos_at_point got point (%g, %g)", (f64)p.x, (f64)p.y);
      return -1;
    }
    return detail::editor_pos_at_point(c, p);
  }

 private:
  detail::EditorCore* live(const ui::Site& site, const char* call) const {
    detail::EditorCore* c = core.ptr();
    if (!c)
      detail::editor_misuse(site, "call it on the handle use_editor returned while that component is mounted",
                            "%s on a handle without an editor", call);
    return c;
  }
};

// The editor of the calling component (a hook): init() makes the first state, on mount only.
//   editor::EditorHandle ed = editor::use_editor([] { return model::state_create({.plugins = plugins}); });
// Passing a state instead of init fails to compile with the fix (tests/compile_fail/editor_init.cpp).
template<typename F> EditorHandle use_editor(F&& init, ui::Site site = ui::Site()) {
  constexpr bool returns_state = requires(F& f, model::StateRef& r) { r = f(); };
  static_assert(returns_state,
                "use_editor(init): init() must return a model::StateRef, for example from model::state_create");
  ui::HookScope scope(site);
  const ui::Ref<detail::EditorCore> core = ui::use_ref(detail::EditorCore{});
  detail::EditorCore* c = core.ptr();
  if (c && !c->initialized) {
    c->initialized = true;
    c->site = site;
    c->self = core;
    c->view.user = c;
    c->view.dispatch = &detail::editor_view_dispatch;
    c->view.line_boundary = &detail::editor_line_boundary;
    c->view.vertical_move = &detail::editor_vertical_move;
    // Render scratch for typical paragraphs, so typing does not grow it a few bytes at a time.
    c->seg_text.buf.reserve(512);
    c->seg_runs.reserve(32);
    c->label.buf.reserve(64);
    // The placer swaps its lists of marked blocks every run: both get room now, so neither grows
    // at the first runs.
    c->marks.reserve(8);
    c->marked.reserve(8);
    c->marked_next.reserve(8);
    // Moves list a textblock's lines, and input waiting for the layout queues up: room for both.
    c->items.reserve(32);
    c->ring.reserve(16);
    c->ring_text.buf.reserve(64);
    model::StateRef state;
    if constexpr (returns_state) state = init();  // guarded: a wrong init reports only the static_assert
    if (!state) detail::editor_misuse(site, "return a state from model::state_create", "use_editor's init returned no state");
    else {
      detail::editor_install(c, move(state));
      detail::editor_collect_hooks(c, site);
    }
  }
  return EditorHandle{core};
}

// Shows the editor: a textbox of block rows that scrolls inside props.classes' box. One view per
// editor: a second one stays empty (a misuse) until the first unmounts.
inline ui::Node* editor_view(const EditorHandle& editor, const EditorViewProps& props = {},
                             ui::Site site = ui::Site()) {
  if (!editor.core.ptr()) {
    detail::editor_misuse(site, "pass the handle use_editor returned in this component or a mounted parent",
                          "editor_view got a handle without an editor");
    return ui::div(props.classes);
  }
  f32 caret_width = props.caret_width;
  if (!(caret_width > 0) || !__builtin_isfinite(caret_width)) {
    detail::editor_misuse(site, "pass a caret width in logical px above 0 (1 is a device px at scale 1)",
                          "editor_view got caret_width %g", (f64)caret_width);
    caret_width = 1;
  }
  const detail::EditorViewComponentProps p = {.core = editor.core,
                                              .classes = props.classes,
                                              .label = props.label,
                                              .on_scroll = props.on_scroll,
                                              .on_hover_change = props.on_hover_change,
                                              .on_doc_change = props.on_doc_change,
                                              .on_interaction_change = props.on_interaction_change,
                                              .on_placed = props.on_placed,
                                              .on_context_menu = props.on_context_menu,
                                              .on_copy_code = props.on_copy_code,
                                              .doc_dir = props.doc_dir,
                                              .on_open_attachment = props.on_open_attachment,
                                              .on_reveal_attachment = props.on_reveal_attachment,
                                              .site = site,
                                              .caret_blink_ms = props.caret_blink_ms,
                                              .caret_blink_stop_ms = props.caret_blink_stop_ms,
                                              .caret_width = caret_width,
                                              .editable = (u8)(props.editable ? 1 : 0),
                                              .modal_open = (u8)(props.modal_open ? 1 : 0),
                                              .placeholder = props.placeholder};
  // Keyed by the editor (another handle remounts the view) and the call site (two views of one
  // editor side by side keep distinct keys, so the misuse report is the only diagnostic).
  const u64 key = (((u64)editor.core.index << 32) | editor.core.gen) ^ ((u64)(usize)site.file * 0x9E3779B97F4A7C15ull) ^
                  ((u64)site.line << 20) ^ site.column;
  return ui::component(detail::editor_view_component, p)->key(key);
}

}  // namespace iw::editor

// The registry of mounted owners and the placer of the caret and selection marks.
#include "rich_editor_marks.h"
// Moves that read the layout, and input waiting for it.
#include "rich_editor_motion.h"
// Presses, drags and the position at a point.
#include "rich_editor_pointer.h"

#pragma once
// In-app theme picker dialog (TitleBar palette button): lists every Inkwell theme grouped by mode
// support with 3-color swatches, search filtering, and Light / Dark / System mode switching.
// Arrow navigation, typing, pointer hover, and mode toggles live-preview on the entire editor.
// Confirming (Enter, clicking a theme, or Apply) persists both theme and mode and returns focus to
// the document. Cancelling (Escape, Cancel, backdrop click, or unmount) restores both the prior
// theme and mode cleanly; keyboard Escape returns focus to the TitleBar trigger button.
#include "document.h"
#include "ui/components/button.h"
#include "ui/components/dialog.h"
#include "ui/components/input.h"
#include "ui/components/menu.h"
#include "ui/components/numeric_attr.h"
#include "ui/components/toggle_group.h"
#include "ui/icons.h"
#include "ui/runtime.h"
#include "ui/theme.h"
#include "ui/virtual_list.h"

namespace editor_app {

using namespace iw;
using namespace iw::ui;
using namespace iw::ui::components;
namespace ov = iw::ui::overlay;

// Background clear color for the OS window before its first GPU frame, matching the active theme.
inline Color window_background(const ui::Theme& t) {
  const ui::ThemeRow& r = t.row();
  const Slice<const u32> colors = ui::theme_palette(t.dark(r) ? r.dark : r.light);
  return rgb(colors.len ? colors[0] : 0xFFFFFFu);
}

namespace detail {

inline constexpr u16 kThemeHeader = 0x8000;
inline constexpr const char* kThemeGroups[] = {"Light and dark", "Dark only", "Light only"};

inline char theme_fold_ascii(char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; }

inline bool theme_name_match(const char* name, Str q) {
  for (const char* s = name;; ++s) {
    usize k = 0;
    while (k < q.len() && s[k] && theme_fold_ascii(s[k]) == theme_fold_ascii(q[k])) ++k;
    if (k == q.len()) return true;
    if (!*s) return false;
  }
}

struct EditorThemeModel {
  Theme* theme = nullptr;
  Str list_id;
  String query;
  Array<u16> rows;
  u32 counts[3] = {};
  u32 header_at[3] = {kNoIndex, kNoIndex, kNoIndex};
  u32 matches = 0;
  const ThemeRow* committed_row = nullptr;
  ThemeMode committed_mode = ThemeMode::System;
  const ThemeRow* shown_row = nullptr;
  ThemeMode shown_mode = ThemeMode::System;
  i32 cursor = -1;
  u64 version = 0;
  u64 stamp = 0;
  bool placed = false;
  bool reveal = false;  // scroll_to_index on keyboard/filter navigation, not pointer hover

  void start(Theme* t, Str id) {
    theme = t;
    list_id = id;
    rows.reserve((u32)themes().len + 3);
    filter();
    committed_row = shown_row = &t->row();
    committed_mode = shown_mode = t->mode();
    cursor = ordinal_of(shown_row);
  }

  void filter() {
    rows.clear();
    matches = 0;
    const Slice<const ThemeRow> all = themes();
    for (u32 g = 0; g < 3; ++g) {
      header_at[g] = rows.len;
      rows.push(u16(kThemeHeader | g));
      counts[g] = 0;
      for (u32 i = 0; i < all.len; ++i) {
        if (all[i].group != g || !theme_name_match(all[i].name, query.str())) continue;
        rows.push((u16)i);
        ++counts[g];
      }
      if (!counts[g]) {
        rows.pop();
        header_at[g] = kNoIndex;
      }
      matches += counts[g];
    }
    ++version;
  }

  u32 row_of(i32 k) const {
    u32 at = 0;
    for (u32 g = 0; g < 3; ++g) {
      if (!counts[g]) continue;
      if ((u32)k < counts[g]) return at + 1 + (u32)k;
      k -= (i32)counts[g];
      at += 1 + counts[g];
    }
    return kNoIndex;
  }

  i32 ordinal_at(u32 i) const {
    if (i >= rows.len || (rows[i] & kThemeHeader)) return -1;
    u32 headers = 0;
    for (u32 at : header_at) headers += at != kNoIndex && at < i;
    return (i32)(i - headers);
  }

  i32 ordinal_of(const ThemeRow* t) const {
    i32 k = 0;
    for (u16 r : rows) {
      if (r & kThemeHeader) continue;
      if (&themes()[r] == t) return k;
      ++k;
    }
    return -1;
  }

  void preview_row(i32 k, bool scroll) {
    cursor = k;
    shown_row = &themes()[rows[row_of(k)]];
    reveal = scroll;
    ++stamp;
    theme->set_row(*shown_row);
  }

  void preview_mode(ThemeMode mode) {
    shown_mode = mode;
    ++stamp;
    theme->set_mode(mode);
  }

  void retarget() {
    cursor = ordinal_of(shown_row);
    if (cursor < 0) {
      if (matches) {
        preview_row(0, true);
        return;
      }
      if (committed_row) {
        shown_row = committed_row;
        if (theme && &theme->row() != committed_row) theme->set_row(*committed_row);
      }
    }
    reveal = cursor >= 0;
    ++stamp;
  }

  void commit() {
    committed_row = shown_row;
    committed_mode = shown_mode;
    ++stamp;
  }

  bool restore() {
    if (!theme || !committed_row) return false;
    const bool row_changed = shown_row != committed_row || &theme->row() != committed_row;
    const bool mode_changed = shown_mode != committed_mode || theme->mode() != committed_mode;
    if (!row_changed && !mode_changed) return false;
    shown_row = committed_row;
    shown_mode = committed_mode;
    cursor = ordinal_of(committed_row);
    reveal = false;
    ++stamp;
    if (&theme->row() != committed_row) theme->set_row(*committed_row);
    if (theme->mode() != committed_mode) theme->set_mode(committed_mode);
    return true;
  }
};

inline Node* theme_dialog_row(Ui& ui, const EditorThemeModel& m, u32 i) {
  const u16 entry = m.rows[i];
  if (entry & kThemeHeader) {
    const u32 g = entry & 3u;
    return ui
        .div("flex h-8 items-center border-b border-border/50 bg-background px-2 text-xs font-medium text-muted-foreground select-none",
             ui.fmt("%s (%u)", kThemeGroups[g], m.counts[g]))
        ->role("none")
        ->data("slot", "theme-picker-group");
  }
  const ThemeRow& t = themes()[entry];
  const u16 palette = m.theme->dark(t) ? t.dark : t.light;
  auto swatch = [&](u32 column) {
    return ui.div("h-4 w-3 bg-(--swatch)")->var("--swatch", iw::ui::detail::theme_palette_text(palette, column));
  };
  const bool committed = &t == m.committed_row;
  Node* n = ui.div("flex h-8 cursor-default items-center gap-2 px-2 text-sm select-none "
                   "hover:bg-primary-text/10 hover:text-primary-text "
                   "aria-selected:bg-primary-text/15 aria-selected:text-primary-text",
                   ui.div("flex shrink-0 overflow-hidden rounded-none border border-border", swatch(0), swatch(6), swatch(1))
                       ->aria("hidden", "true"),
                   ui.text("min-w-0 flex-1 truncate", cstr(t.name)),
                   committed ? ui.icon("size-4 shrink-0 text-primary-text", icons::Check) : nullptr)
                ->attr("id", iw::ui::components::detail::decimal_attr_value(ui, entry, m.list_id, "-"))
                ->data("slot", "theme-picker-item")
                ->aria("posinset", iw::ui::components::detail::decimal_attr_value(ui, (u32)m.ordinal_at(i) + 1))
                ->aria("setsize", iw::ui::components::detail::decimal_attr_value(ui, m.matches));
  if (committed) n->aria("current", "true");
  return n;
}

inline void theme_dialog_confirm(App* app, Ref<EditorThemeModel> model, StateHandle<u32> tick) {
  EditorThemeModel& mdl = model.get();
  if (!mdl.shown_row) return;
  mdl.commit();
  tick.set(tick.get() + 1);
  theme_commit(app, *mdl.committed_row, mdl.committed_mode);
}

inline void theme_dialog_cancel(App* app, Ref<EditorThemeModel> model, StateHandle<u32> tick, bool keyboard) {
  EditorThemeModel& mdl = model.get();
  if (mdl.restore()) tick.set(tick.get() + 1);
  theme_close(app, keyboard);
}

}  // namespace detail

struct ThemeDialogProps {
  App* app = nullptr;
  bool operator==(const ThemeDialogProps&) const = default;
};

// Focus helper declared in editor_app.h before mounting ThemeDialog (forward-declared here).
inline void focus_document(App* app, Document* doc, bool visible);

inline Node* ThemeDialogBody(Ui& ui, const ThemeDialogProps& p) {
  App* app = p.app;
  Theme* theme = use_theme(ui);
  if (!theme) return nullptr;
  const StateHandle<u32> tick = ui.use_state(0u);
  const Ref<detail::EditorThemeModel> model = ui.use_ref(detail::EditorThemeModel{});
  const Ref<Element*> search_ref = ui.use_ref<Element*>(nullptr);
  const Str list_id = ui.use_id();
  const Str title_id = ui.use_id();
  const VirtualListHandle list = use_virtual_list(ui);
  detail::EditorThemeModel& m = model.get();
  if (!m.theme) m.start(theme, list_id);

  const ThemeRow& row = theme->row();
  const u32 cursor_row = m.cursor >= 0 ? m.row_of(m.cursor) : kNoIndex;

  Node* input = Input(ui, {.placeholder = "Search themes",
                           .on_input =
                               [model, tick](Event& e) {
                                 detail::EditorThemeModel& mdl = model.get();
                                 mdl.query.clear();
                                 mdl.query.append(e.text);
                                 mdl.filter();
                                 mdl.retarget();
                                 tick.set(tick.get() + 1);
                               }})
                    ->ref(search_ref)
                    ->role("combobox")
                    ->aria("label", "Search themes")
                    ->aria("expanded", "true")
                    ->aria("autocomplete", "list")
                    ->test_id("editor-theme-search");
  if (cursor_row != kNoIndex) {
    input->aria("activedescendant",
                iw::ui::components::detail::decimal_attr_value(ui, m.rows[cursor_row], list_id, "-"));
  }
  input->on_key_down([app, model, tick](Event& e) {
    if (e.current->text_field() && e.current->text_field()->ime.active) return;
    detail::EditorThemeModel& mdl = model.get();
    if (iw::ui::components::detail::menu_editable_accept(e)) {
      if (mdl.cursor < 0) return;
      detail::theme_dialog_confirm(app, model, tick);
      return;
    }
    if (e.key == platform::Key::Escape && !e.mods && !e.prevented) {
      e.prevent_default();
      detail::theme_dialog_cancel(app, model, tick, true);
      return;
    }
    const i32 next = iw::ui::components::detail::menu_editable_destination(e, mdl.cursor, (i32)mdl.matches);
    if (next < 0 || next == mdl.cursor) return;
    mdl.preview_row(next, true);
    tick.set(tick.get() + 1);
  });

  const bool one_mode = row.modes() != ThemeGroup::Both;
  const Str shown_mode = !one_mode ? theme_mode_name(m.shown_mode)
                         : row.modes() == ThemeGroup::DarkOnly ? Str("dark")
                                                               : Str("light");
  constexpr Str kModeItem =
      "data-[state=on]:bg-primary-text/15 data-[state=on]:text-primary-text "
      "data-[state=on]:border-input data-[state=on]:hover:bg-primary-text/20 "
      "data-[state=on]:hover:text-primary-text "
      "disabled:data-[state=on]:bg-muted disabled:data-[state=on]:text-muted-foreground "
      "disabled:data-[state=on]:border-input";
  Node* modes = ToggleGroup(ui,
                            ToggleGroupProps{.value = shown_mode,
                                             .disabled = one_mode,
                                             .variant = ToggleVariant::Outline,
                                             .size = ToggleSize::Sm,
                                             .label = "Mode",
                                             .on_value_change =
                                                 [model, tick](Str value) {
                                                   ThemeMode mode = ThemeMode::System;
                                                   if (!theme_mode_parse(value, &mode)) return;
                                                   model.get().preview_mode(mode);
                                                   tick.set(tick.get() + 1);
                                                 }},
                            ToggleGroupItem(ui, ToggleGroupItemProps{.value = "light", .classes = kModeItem},
                                            ui.icon("size-3.5", icons::Sun), "Light"),
                            ToggleGroupItem(ui, ToggleGroupItemProps{.value = "dark", .classes = kModeItem},
                                            ui.icon("size-3.5", icons::Moon), "Dark"),
                            ToggleGroupItem(ui, ToggleGroupItemProps{.value = "system", .classes = kModeItem},
                                            ui.icon("size-3.5", icons::Monitor), "System"));
  Node* hint = one_mode ? ui.div("min-w-0 flex-1 truncate text-xs text-muted-foreground",
                                 ui.fmt("%s has only a %s mode", row.name,
                                        row.modes() == ThemeGroup::DarkOnly ? "dark" : "light"))
                        : nullptr;

  Node* results = VirtualList(
      ui, {.count = m.rows.len,
           .focusable = false,
           .keyboard = false,
           .initial_align = ScrollAlign::Center,
           .row = [model](Ui& u, u32 i) { return detail::theme_dialog_row(u, model.get(), i); },
           .row_height = 32,
           .initial_index = cursor_row != kNoIndex ? cursor_row : 0,
           .version = (m.version << 1) | (u64)theme->dark(themes()[0]),
           .classes = "h-80 rounded-none border border-border bg-background",
           .handle = list,
           .row_state =
               [model](u32 i) -> u32 {
                 const detail::EditorThemeModel& mdl = model.get();
                 if (mdl.rows[i] & detail::kThemeHeader) return 0;
                 const ThemeRow* t = &themes()[mdl.rows[i]];
                 return (t == mdl.shown_row && mdl.cursor >= 0 ? kRowStateSelected | kRowStateCursor : 0u) |
                        (t == mdl.committed_row ? kRowStateApp : 0u);
               },
           .row_state_version = m.stamp,
           .group_header =
               [model](u32 i) {
                 u32 header = kNoIndex;
                 for (u32 at : model.get().header_at)
                   if (at != kNoIndex && at <= i) header = at;
                 return header;
               },
           .aria_label = "Themes"});
  Node* empty = ui.div(m.matches ? Str("hidden")
                                 : Str("absolute inset-0 flex items-center justify-center text-sm text-muted-foreground"),
                       "No themes match")
                    ->role("status");
  if (m.matches) empty->aria("hidden", "true");
  Node* body = ui.div("relative", results, empty)
                   ->on_pointer_down([list](Event& e) {
                     if (list.index_of(e.target) != kNoIndex) e.prevent_default();  // keep focus on the search input
                   })
                   ->on(EventType::PointerMove,
                        [model, list, tick](Event& e) {
                          detail::EditorThemeModel& mdl = model.get();
                          const i32 k = mdl.ordinal_at(list.index_of(e.target));
                          if (k < 0 || k == mdl.cursor) return;
                          mdl.preview_row(k, false);
                          tick.set(tick.get() + 1);
                        })
                   ->on_click([app, model, list, tick](Event& e) {
                     detail::EditorThemeModel& mdl = model.get();
                     const i32 k = mdl.ordinal_at(list.index_of(e.target));
                     if (k < 0) return;
                     if (k != mdl.cursor) {
                       mdl.preview_row(k, false);
                       tick.set(tick.get() + 1);
                     }
                     detail::theme_dialog_confirm(app, model, tick);
                   });

  ui.use_layout_effect(
      [model, list] {
        detail::EditorThemeModel& mdl = model.get();
        if (!mdl.placed) {
          mdl.placed = true;
          return;
        }
        if (mdl.reveal && mdl.cursor >= 0) {
          mdl.reveal = false;
          list.scroll_to_index(mdl.row_of(mdl.cursor), ScrollAlign::Nearest);
        }
      },
      m.version, m.stamp);
  ui.use_effect([model] {
    return [model] {
      if (detail::EditorThemeModel* mdl = model.ptr()) mdl->restore();
    };
  });

  const bool apply_disabled = m.cursor < 0 && m.shown_mode == m.committed_mode;
  Node* footer = ui.div(kDialogFooter,
                        Button(ui,
                               {.variant = ButtonVariant::Outline,
                                .on_click = [app, model, tick] { detail::theme_dialog_cancel(app, model, tick, false); }},
                               "Cancel")
                            ->test_id("editor-theme-cancel"),
                        Button(ui,
                               {.disabled = apply_disabled,
                                .on_click = [app, model, tick] { detail::theme_dialog_confirm(app, model, tick); }},
                               "Apply")
                            ->test_id("editor-theme-apply"))
                     ->data("slot", "dialog-footer");

  Node* box = ui.div(kDialogContent,
                     ui.div(kDialogHeader, ui.el(Tag::H2, kDialogTitle, "Theme")->attr("id", title_id)->data("slot", "dialog-title"))
                         ->data("slot", "dialog-header"),
                     ui.div("flex w-full flex-col gap-2", input, ui.div("flex items-center gap-2", modes, hint), body)
                         ->data("slot", "theme-picker"),
                     footer)
                  ->role("dialog")
                  ->aria("labelledby", title_id)
                  ->data("slot", "dialog-content")
                  ->test_id("editor-theme-dialog")
                  ->on_key_down([app, model, tick](Event& e) {
                    if (e.prevented || e.mods || e.key != platform::Key::Escape) return;
                    e.prevent_default();
                    detail::theme_dialog_cancel(app, model, tick, true);
                  });

  return ov::Modal(ui,
                   ov::ModalProps{.backdrop = kDialogOverlay,
                                  .backdrop_slot = "dialog-overlay",
                                  .portal = {.slot = "dialog-portal"},
                                  .layer = {.on_escape_key_down =
                                                [app, model, tick](Event& e) {
                                                  e.prevent_default();
                                                  detail::theme_dialog_cancel(app, model, tick, true);
                                                },
                                            .on_dismiss = [app, model, tick] { detail::theme_dialog_cancel(app, model, tick, false); }},
                                  .focus = {.initial_focus = search_ref,
                                            .on_unmount_auto_focus = [](Event& e) { e.prevent_default(); }}},
                   box);
}

inline Node* ThemeDialog(Ui& ui, const ThemeDialogProps& p) {
  App* app = p.app;
  app->theme_tick = ui.use_state<u32>(0);
  const Ref<bool> was_open = ui.use_ref<bool>(false);
  Document* doc = ui.document();
  ui.use_layout_effect(
      [app, doc, was_open] {
        const bool open = app->theme_open;
        const bool prev = was_open.get();
        was_open.set(open);
        if (!prev || open) return;
        if (app->theme_cancel_keyboard) {
          app->theme_cancel_keyboard = false;
          if (Element* wrap = app->theme_button.get()) {
            Element* trigger = wrap->tag == Tag::Button ? wrap : wrap->first;
            if (trigger) {
              focus(doc, trigger, true);
              return;
            }
          }
        }
        focus_document(app, doc, last_input_keyboard(doc));
      },
      app->theme_open);
  if (!app->theme_open) return nullptr;
  return ui.c(ThemeDialogBody, p);
}

}  // namespace editor_app

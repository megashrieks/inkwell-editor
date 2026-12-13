// The editor's bench, the numbers of section 5 of the T5 design (#378):
//
//   editor --bench OUT.json --scenario type|open|memory [--blocks N] [--plugins all|none] [file.md]
//
// in a release build, on a window (apps/editor/editor.cpp), written as JSON the way
// apps/files/bench_run.h writes Files' numbers. Without a file the document is seeded_markdown's:
// 10,000 blocks (1,360,027 bytes) or --blocks N, written beside OUT.json and removed at the end.
//
//   type    The caret at the end of the middle block (block 5,000 of 10,000), then 300 characters
//           of "the quick brown fox ...", a key and a frame each. A sample is the key's event time
//           to the end of its frame, the GPU's work finished: median, p90 and max. Then the
//           counters of those keys (EditorStats and the app's), history_memory(), and undo back to
//           the file's state: the undos, the last one's frame (where the dirty check compares the
//           document with the saved one, once: "compares": 1) and whether the window is clean.
//   open    The process start to the window's first frame, split into the read, the markdown
//           decode, the state and the first frame, and the rows that frame mounted.
//   memory  Private bytes with the empty document, after the open and after the 300 keys, the
//           bytes per block the open added, and history_memory() after the keys.
//
// A run that cannot measure what it reports writes "rejected" with its reason (and the samples so
// far) and exits 1: a key whose character did not land ("missing-key"), a key whose frame rendered
// no row ("no-frame"), a read-only document ("read-only"), the GPU backend replaced during the run
// ("backend-changed"). The tests (tests/test_editor_app.cpp) run it on a Screen with a fake clock,
// where every frame takes 1 ms: the times come only from a window on a GPU or a remote machine.
#pragma once
#include "document.h"
#include "format/json.h"
#include "model/history.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace editor_app::bench {

enum class Scenario : u8 { Type, Open, Memory };

inline const char* scenario_name(Scenario s) {
  switch (s) {
    case Scenario::Type: return "type";
    case Scenario::Open: return "open";
    case Scenario::Memory: return "memory";
  }
  return "type";
}

inline bool parse_scenario(Str name, Scenario* out) {
  for (u8 i = 0; i <= (u8)Scenario::Memory; i++) {
    const Scenario s = (Scenario)i;
    if (name == cstr(scenario_name(s))) {
      *out = s;
      return true;
    }
  }
  return false;
}

constexpr u32 kBlocks = 10000;       // the seeded document without --blocks
constexpr u32 kMaxBlocks = 1000000;  // --blocks at most: about 136 MB of markdown
constexpr u32 kKeys = 300;           // the characters typed
constexpr const char kTyped[] = "the quick brown fox jumps over the lazy dog ";

// The bench's part of the command line (editor.cpp parse_args).
struct Options {
  String out;  // --bench OUT.json; empty: no bench
  Scenario scenario = Scenario::Type;
  bool scenario_given = false;
  u32 blocks = 0;  // --blocks N; 0: not given
};

enum class Arg : u8 { Other, Taken, Bad };

// Reads the bench's option at args[i] with its value: Taken (i is then at the value), Bad for a
// missing or wrong value ("--blocks 0", "--scenario scroll"), Other for any other argument.
inline Arg parse_option(Slice<const char*> args, usize& i, Options& o) {
  const char* a = args[i];
  const bool out = strcmp(a, "--bench") == 0, scenario = strcmp(a, "--scenario") == 0, blocks = strcmp(a, "--blocks") == 0;
  if (!out && !scenario && !blocks) return Arg::Other;
  if (i + 1 >= args.len) return Arg::Bad;
  const char* v = args[++i];
  if (out) {
    if (!v[0] || o.out.len()) return Arg::Bad;
    o.out.append(cstr(v));
  } else if (scenario) {
    if (!parse_scenario(cstr(v), &o.scenario)) return Arg::Bad;
    o.scenario_given = true;
  } else {
    u64 n = 0;
    for (const char* p = v; *p; p++) {
      if (*p < '0' || *p > '9') return Arg::Bad;
      n = n * 10 + (u64)(*p - '0');
      if (n > kMaxBlocks) return Arg::Bad;
    }
    if (!n) return Arg::Bad;
    o.blocks = (u32)n;
  }
  return Arg::Taken;
}

// What is wrong with the bench's options once every argument is read (file: a document was
// given), or null: "editor --blocks 500" gives "--blocks needs --bench".
inline const char* check(const Options& o, bool file) {
  if (!o.out.len()) {
    if (o.scenario_given) return "--scenario needs --bench";
    return o.blocks ? "--blocks needs --bench" : nullptr;
  }
  if (!o.scenario_given) return "--bench needs --scenario type, open or memory";
  if (o.blocks && file) return "--blocks seeds a document: leave out the file";
  return nullptr;
}

// xorshift32: the same document on every machine and in every run.
struct Rng {
  u32 s = 0x2545F491u;
  u32 below(u32 n) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s % n;
  }
};

constexpr const char* kWords[] = {
    "the",    "notes",   "draft",  "plan",    "review", "team",    "week",   "design", "change", "budget", "meeting", "client",
    "report", "summary", "update", "release", "issue",  "page",    "table",  "chart",  "list",   "link",   "focus",   "goal",
    "task",   "owner",   "date",   "time",    "order",  "move",    "build",  "test",   "write",  "read",   "check",   "share",
    "point",  "field",   "value",  "month",   "year",   "quarter", "number", "result", "source", "record", "detail",  "status"};
constexpr u32 kWordCount = sizeof kWords / sizeof kWords[0];

inline void append_words(String& out, Rng& r, u32 n) {
  for (u32 w = 0; w < n; w++) {
    if (w) out.append(' ');
    out.append(cstr(kWords[r.below(kWordCount)]));
  }
}

// A markdown document of n blocks, the same bytes every time: in every 20 blocks a heading (levels
// 1 to 3, ending in the block's number), a bulleted list, a numbered list, a code block, a quote and
// 15 paragraphs of 20 to 28 words with bold, italic, link and code marks. 10,000 blocks are
// 1,360,027 bytes. Blocks 0, 20, 40 and so on (block 5,000 too) are paragraphs. Without the plugins
// (--plugins none) a list, the code block and the quote are paragraphs: n blocks either way.
inline void seeded_markdown(u32 n, String& out) {
  out.clear();
  Rng r;
  for (u32 i = 0; i < n; i++) {
    if (i) out.append("\n\n");
    switch (i % 20) {
      case 1:
        for (u32 l = 0; l < 1 + (i / 20) % 3; l++) out.append('#');
        out.append(' ');
        append_words(out, r, 2 + r.below(3));
        out.appendf(" %u", i);
        break;
      case 6:
      case 11:
        for (u32 k = 0; k < 3; k++) {
          if (k) out.append('\n');
          if (i % 20 == 6) out.append("- ");
          else out.appendf("%u. ", k + 1);
          append_words(out, r, 3 + r.below(3));
        }
        break;
      case 14:
        out.append("```");
        for (u32 k = 0; k < 3; k++) {
          out.append('\n');
          append_words(out, r, 2 + r.below(4));
        }
        out.append("\n```");
        break;
      case 17:
        out.append("> ");
        append_words(out, r, 8 + r.below(5));
        out.append('.');
        break;
      default: {
        const u32 words = 20 + r.below(9);
        for (u32 w = 0; w < words; w++) {
          if (w) out.append(' ');
          const char* word = kWords[r.below(kWordCount)];
          if (w == 1 && i % 3 == 0) out.appendf("**%s**", word);
          else if (w == 4 && i % 4 == 0) out.appendf("*%s*", word);
          else if (w == 7 && i % 5 == 0) out.appendf("[%s](https://example.com/notes/%u)", word, i);
          else if (w == 10 && i % 7 == 0) out.appendf("`%s`", word);
          else out.append(cstr(word));
        }
        out.append('.');
      }
    }
  }
  out.append('\n');
}

// Writes seeded_markdown(blocks) beside out, an absolute path, and puts the file's path in path:
// out "C:\runs\type.json" with 10,000 blocks writes "C:\runs\editor-bench-10000.md". False when
// it cannot be written (out's folder is missing).
inline bool write_seed(Str out, u32 blocks, String& path) {
  String md;
  seeded_markdown(blocks, md);
  char name[32];
  snprintf(name, sizeof name, "editor-bench-%u.md", blocks);
  ArenaScope scope(scratch());
  path.clear();
  path.append(fs::path_join(scratch(), fs::path_parent(out), cstr(name)));
  return file_write(path.str(), md.str().ptr, md.len());
}

// The position at the end of block index's text: the end of its last textblock (a list's last
// item, a quote's last paragraph). -1 when the block ends in a block without text (a rule).
inline i32 end_of_block(const model::Node* doc, i32 index) {
  if (index < 0 || index >= doc->child_count()) return -1;
  i32 pos = doc->content().offset_at(index);
  const model::Node* n = doc->child(index);
  while (!n->is_textblock()) {
    if (n->is_leaf() || !n->child_count()) return -1;
    const model::Node* last = n->child(n->child_count() - 1);
    pos += 1 + n->content_size() - last->node_size();
    n = last;
  }
  return pos + 1 + n->content_size();
}

// The block the keys go to: the middle one (5,000 of 10,000), or the first after it that ends in
// text; -1 when none does. *pos: the end of its text.
inline i32 caret_block(const model::Node* doc, i32* pos) {
  for (i32 b = doc->child_count() / 2; b < doc->child_count(); b++) {
    *pos = end_of_block(doc, b);
    if (*pos >= 0) return b;
  }
  return -1;
}

inline f64 ms_between(u64 a, u64 b) { return (f64)(i64)(b - a) * 1e-6; }

struct Samples {
  Array<f64> v;
  // The samples in order, in scratch().
  const f64* sorted() const {
    f64* s = arena_array<f64>(scratch(), v.len);
    memcpy(s, v.data, v.len * sizeof(f64));
    for (u32 i = 1; i < v.len; i++) {
      const f64 x = s[i];
      u32 j = i;
      for (; j > 0 && s[j - 1] > x; j--) s[j] = s[j - 1];
      s[j] = x;
    }
    return s;
  }
  f64 median() const {
    if (!v.len) return 0;
    ArenaScope scope(scratch());
    const f64* s = sorted();
    return v.len % 2 ? s[v.len / 2] : (s[v.len / 2 - 1] + s[v.len / 2]) * 0.5;
  }
  // The nearest rank: the 270th of 300 samples.
  f64 p90() const {
    if (!v.len) return 0;
    ArenaScope scope(scratch());
    return sorted()[(u32)ceil(0.9 * (f64)v.len) - 1];
  }
  f64 max() const {
    f64 m = 0;
    for (const f64 x : v) m = x > m ? x : m;
    return m;
  }
};

// main()'s times (time_ns()), for open.
struct Startup {
  u64 process = 0;  // the process started (platform::process_start_time_ns)
  u64 main = 0;     // main() began
  u64 seed = 0;     // the nanoseconds main() took to write the seeded file, before the read
  u64 shown = 0;    // the window's first frame (platform::ShowTiming::shown)
};

struct Run {
  Scenario scenario = Scenario::Type;
  PluginSet plugins = PluginSet::All;
  bool gpu = false;     // the window draws on the GPU (false: on the CPU)
  bool seeded = false;  // the document is seeded_markdown's
  Str path;             // memory: the file opened after the empty document
  Startup startup;
};

// The counters a key moves (deltas over the 300 keys go in "counters").
struct Counters {
  editor::EditorStats view;
  u64 find = 0, count = 0, outline = 0, compares = 0;
};

inline Counters counters_of(App* app) {
  return {app->ed.stats(), app->find_work.scanned, app->count_work.scanned, app->outline_work.scanned, app->dirty_compares};
}

inline void write_counters(String& o, const Counters& a, const Counters& b) {
  using ull = unsigned long long;
  o.appendf(",\n  \"counters\": {\"transactions\": %llu, \"rows_rendered\": %llu, \"rows_mounted\": %llu, "
            "\"blocks_rendered\": %llu, \"model_allocs\": %llu, \"view_allocs\": %llu, \"map_visits\": %llu, "
            "\"find_scanned\": %llu, \"count_scanned\": %llu, \"outline_scanned\": %llu, \"dirty_compares\": %llu}",
            (ull)(b.view.transactions - a.view.transactions), (ull)(b.view.rows_rendered - a.view.rows_rendered),
            (ull)(b.view.rows_mounted - a.view.rows_mounted), (ull)(b.view.blocks_rendered - a.view.blocks_rendered),
            (ull)(b.view.model_allocs - a.view.model_allocs), (ull)(b.view.view_allocs - a.view.view_allocs),
            (ull)(b.view.map_visits - a.view.map_visits), (ull)(b.find - a.find), (ull)(b.count - a.count),
            (ull)(b.outline - a.outline), (ull)(b.compares - a.compares));
}

inline void write_history(String& o, const model::EditorState& s) {
  const model::HistoryMemory m = model::history_memory(s);
  o.appendf(",\n  \"history\": {\"items\": %llu, \"item_bytes\": %llu, \"step_bytes\": %llu}", (unsigned long long)m.items,
            (unsigned long long)m.item_bytes, (unsigned long long)m.step_bytes);
}

inline platform::Key key_of(char c) {
  return c == ' ' ? platform::Key::Space : (platform::Key)((u16)platform::Key::A + (u16)(c - 'a'));
}

// A typed character as the window delivers it: the key down, its text and the key up, at time t.
template<typename Host> void type_char(Host& h, char c, u64 t) {
  const platform::Key k = key_of(c);
  h.send({.kind = platform::EventKind::KeyDown, .key = k, .time = t});
  h.send({.kind = platform::EventKind::Text, .codepoint = (u32)c, .time = t});
  h.send({.kind = platform::EventKind::KeyUp, .key = k, .time = t});
}

// Runs r's scenario on the app's window and puts the JSON in o: 0, or 1 for a rejected run. Host:
//   u64 now()                      the clock of the samples
//   void send(platform::Event)     input as the window delivers it
//   void frame()                   one frame, its GPU work finished
//   bool pending()                 the runtime asks for a frame
//   bool alive()                   the window is open (pumps its messages)
//   bool wait(done, seconds)       pumps and runs frames until done(), false after seconds
//   platform::MemoryUsage memory()
//   bool backend_changed           the GPU backend was replaced
template<typename Host> i32 run(Host& h, App* app, const Run& r, String& o) {
  o.clear();
  o.appendf("{\n  \"scenario\": \"%s\",\n  \"plugins\": \"%s\",\n  \"gpu\": %s", scenario_name(r.scenario),
            r.plugins == PluginSet::None ? "none" : "all", r.gpu ? "true" : "false");
  // A rejected run reports the samples it took, unless the backend changed under it: those span two.
  auto reject = [&](const char* reason, const Samples* s = nullptr) -> i32 {
    if (h.backend_changed) {
      reason = "backend-changed";
      s = nullptr;
    }
    o.appendf(",\n  \"rejected\": {\"reason\": \"%s\"", reason);
    if (s && s->v.len)
      o.appendf(", \"count\": %u, \"median_ms\": %.3f, \"p90_ms\": %.3f, \"max_ms\": %.3f", s->v.len, s->median(), s->p90(),
                s->max());
    o.append("}\n}\n");
    return 1;
  };
  auto settle = [&] {
    for (u32 i = 0; i < 16 && h.pending(); i++) h.frame();
  };
  auto document = [&] {
    o.appendf(",\n  \"document\": {\"blocks\": %d, \"bytes\": %llu, \"seeded\": %s}", app->ed.state()->doc->child_count(),
              (unsigned long long)app->opened.bytes, r.seeded ? "true" : "false");
  };
  // The caret at the end of caret_block's text, its block scrolled to the middle of the window.
  i32 block = -1;
  auto place_caret = [&] {
    const model::StateRef st = app->ed.state();
    i32 pos = -1;
    block = caret_block(st->doc.get(), &pos);
    if (block < 0) return false;
    model::Transaction tr = st->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos));
    app->ed.dispatch(tr);
    app->ed.scroll_to_block((u32)block, ui::ScrollAlign::Center);
    settle();
    return true;
  };
  // kKeys characters at the caret, a frame each; keys gets each one's event to the end of its frame.
  auto type_keys = [&](Samples& keys) -> const char* {
    for (u32 k = 0; k < kKeys; k++) {
      if (!h.alive()) return "interrupted";
      const i32 size = app->ed.state()->doc->content_size();
      const u64 rows = app->ed.stats().rows_rendered;
      const u64 t = h.now();
      type_char(h, kTyped[k % (sizeof kTyped - 1)], t);
      h.frame();
      keys.v.push(ms_between(t, h.now()));
      if (app->ed.state()->doc->content_size() != size + 1) return "missing-key";
      if (app->ed.stats().rows_rendered == rows) return "no-frame";
      settle();
    }
    return nullptr;
  };
  if (!app->ed.alive()) return reject("no-editor");

  if (r.scenario == Scenario::Type) {
    if (app->loading && !h.wait([&] { return !app->loading; }, 60)) return reject("read-timeout");
    if (app->read_only.len()) return reject("read-only");
    document();
    if (!place_caret()) return reject("no-text");
    const Counters before = counters_of(app);
    Samples keys;
    if (const char* err = type_keys(keys)) return reject(err, &keys);
    const Counters after = counters_of(app);
    o.appendf(",\n  \"type\": {\"block\": %d, \"keys\": %u, \"median_ms\": %.3f, \"p90_ms\": %.3f, \"max_ms\": %.3f}", block,
              keys.v.len, keys.median(), keys.p90(), keys.max());
    write_counters(o, before, after);
    write_history(o, *app->ed.state());
    // Undo back to the file's state, a frame per undo: the last one ends at the saved depth, where
    // the dirty check compares the document with the saved one (A2).
    const u8 mod = model::kMacKeys ? platform::ModSuper : platform::ModCtrl;
    const u64 compares = app->dirty_compares;
    u32 undos = 0;
    f64 last_ms = 0;
    while (model::undo_depth(*app->ed.state()) != app->saved_depth) {
      const u32 depth = model::undo_depth(*app->ed.state());
      if (undos == kKeys || !h.alive()) return reject("undo");
      const u64 t = h.now();
      h.send({.kind = platform::EventKind::KeyDown, .mods = mod, .key = platform::Key::Z, .time = t});
      h.send({.kind = platform::EventKind::KeyUp, .mods = mod, .key = platform::Key::Z, .time = t});
      h.frame();
      last_ms = ms_between(t, h.now());
      undos++;
      if (model::undo_depth(*app->ed.state()) >= depth) return reject("undo");
      settle();
    }
    const bool clean = !is_dirty(app);
    if (!undos || !clean) return reject("undo");
    o.appendf(",\n  \"undo_to_saved\": {\"undos\": %u, \"last_ms\": %.3f, \"compares\": %llu, \"clean\": %s}", undos, last_ms,
              (unsigned long long)(app->dirty_compares - compares), clean ? "true" : "false");
  } else if (r.scenario == Scenario::Open) {
    const OpenTimes& t = app->opened;
    const Startup& su = r.startup;
    // The first frame showed the file: its read ended before the window's first frame.
    if (app->loading || !t.read_done || t.state > su.shown) return reject("read");
    if (app->read_only.len()) return reject("read-only");
    document();
    const u64 rows = app->ed.stats().rows_mounted;
    if (!rows) return reject("no-rows");
    o.appendf(",\n  \"open_ms\": {\"process_to_main\": %.3f, \"main_to_read\": %.3f, \"read\": %.3f, \"decode\": %.3f, "
              "\"state\": %.3f, \"first_frame\": %.3f, \"process_to_first_frame\": %.3f}",
              ms_between(su.process, su.main), ms_between(su.main + su.seed, t.read), ms_between(t.read, t.read_done),
              ms_between(t.read_done, t.decoded), ms_between(t.decoded, t.state), ms_between(t.state, su.shown),
              ms_between(su.process + su.seed, su.shown));
    o.appendf(",\n  \"seed_ms\": %.3f,\n  \"rows\": %llu", (f64)su.seed * 1e-6, (unsigned long long)rows);
  } else {
    settle();
    const platform::MemoryUsage empty = h.memory();
    open_path(app, r.path);
    if (!h.wait([&] { return !app->loading; }, 60)) return reject("read-timeout");
    if (app->read_only.len()) return reject("read-only");
    settle();
    const platform::MemoryUsage open = h.memory();
    document();
    if (!place_caret()) return reject("no-text");
    Samples keys;
    if (const char* err = type_keys(keys)) return reject(err);
    const platform::MemoryUsage typed = h.memory();
    auto mb = [](u64 bytes) { return (f64)bytes / (1 << 20); };
    o.appendf(",\n  \"memory_mb\": {\"empty\": %.2f, \"open\": %.2f, \"typed\": %.2f}", mb(empty.private_bytes),
              mb(open.private_bytes), mb(typed.private_bytes));
    o.appendf(",\n  \"bytes_per_block\": %.1f",
              (f64)(i64)(open.private_bytes - empty.private_bytes) / (f64)app->ed.state()->doc->child_count());
    write_history(o, *app->ed.state());
  }
  if (h.backend_changed) return reject("backend-changed");
  o.append("\n}\n");
  return 0;
}

}  // namespace editor_app::bench

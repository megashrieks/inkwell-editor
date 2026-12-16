// Inkwell Editor: a native rich-text and Markdown editor built on the Inkwell UI library,
// where plugins provide marks, headings, lists, quotes, code blocks, tables, links, and mentions.
//
//   editor [path]              Opens a window with the file (a missing file opens empty, and the
//                              first save creates it). Ctrl+S saves, Ctrl+Shift+S saves as,
//                              Ctrl+O opens another file, Ctrl+N starts a new document.
//   --help, -h                 Print usage and exit.
//   --version, -v              Print version and exit.
//
// The window: menus (File, Edit, Format, Insert) and document name in the title bar, the document
// below with its text across the window and outline beside it, and the save status at the bottom
// (editor_app.h). Reading, saving, and external file change detection live in document.h. Closing
// with unsaved changes asks first; closing during a save waits for it so no temporary file stays
// beside the document. A save that would remove HTML comments or tags asks first too.
#include "base/base.h"
#include "gpu/surface.h"
#include "platform/platform_util.h"
#include "ui/app_window.h"

#ifndef IW_DEV
#define IW_DEV IW_DEBUG
#endif
#ifndef IW_APP_VERSION
#define IW_APP_VERSION "0.1.0-dev"
#endif

#if IW_DEV
#include "bench.h"
#endif
#include "editor_app.h"
#include "editor_fonts.h"
#if IW_DEBUG
#include "screenshot.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if IW_OS_WINDOWS
#include <corecrt_startup.h>
#include <windows.h>
#else
#include <time.h>
#include <unistd.h>
#endif

namespace editor_app {

static void sleep_ms(u32 ms) {
#if IW_OS_WINDOWS
  Sleep(ms);
#else
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, nullptr);
#endif
}

#if IW_OS_WINDOWS
// Attach to a parent console only on CLI-exit paths when standard streams are not already
// redirected to pipes or files, so GUI launches never flash a console window.
static void attach_console_if_needed() {
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
  const bool have_out = out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN;
  const bool have_err = err && err != INVALID_HANDLE_VALUE && GetFileType(err) != FILE_TYPE_UNKNOWN;
  if (have_out && have_err) return;
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
  if (!have_out) (void)freopen("CONOUT$", "w", stdout);
  if (!have_err) (void)freopen("CONOUT$", "w", stderr);
}
#else
static void attach_console_if_needed() {}
#endif

// The arguments after the program's name, in UTF-8 (in scratch()). On Windows main's argv is in
// the code page, which cannot hold every name (a Greek file name in a Western code page): the
// arguments come from the wide command line instead.
static bool utf8_args(int argc, char** argv, Array<const char*>& out) {
#if IW_OS_WINDOWS
  (void)argc, (void)argv;
  if (_configure_wide_argv(_crt_argv_unexpanded_arguments) || !__wargv) return false;
  for (int i = 1; i < __argc; i++) out.push(pf::util::utf16_to_utf8(scratch(), (const u16*)__wargv[i], wcslen(__wargv[i])).ptr);
#else
  for (int i = 1; i < argc; i++) out.push(argv[i]);
#endif
  return true;
}

struct Options {
  String path;
  bool show_help = false;
  bool show_version = false;
#if IW_DEV
  ui::ThemeMode theme = ui::ThemeMode::System;
  bool has_theme = false;
  PluginSet plugins = PluginSet::All;
  bench::Options bench;
#endif
};

static void print_usage(FILE* out) {
#if IW_DEV
  fprintf(out, "usage: editor [path] [--theme light|dark] [--plugins all|none]\n");
  fprintf(out, "       editor --bench OUT.json --scenario type|open|memory [--blocks N] [--plugins all|none] [path]\n");
#if IW_DEBUG
  fprintf(out, "       editor --screenshot ROUTE OUT.png [options]\n");
#endif
  fprintf(out, "       editor --help | -h | --version | -v\n");
#else
  fprintf(out, "usage: editor [path]\n");
  fprintf(out, "       editor --help | -h | --version | -v\n");
#endif
}

static int print_help() {
  attach_console_if_needed();
  fprintf(stdout, "Inkwell Editor %s\n\n", IW_APP_VERSION);
  print_usage(stdout);
#if IW_DEV
  fprintf(stdout,
          "\noptions:\n"
          "  --theme light|dark   Override the color theme mode (dev/debug only)\n"
          "  -h, --help           Show this help message and exit\n"
          "  -v, --version        Show version information and exit\n");
#else
  fprintf(stdout,
          "\noptions:\n"
          "  -h, --help           Show this help message and exit\n"
          "  -v, --version        Show version information and exit\n");
#endif
  fflush(stdout);
  return 0;
}

static int print_version() {
  attach_console_if_needed();
  fprintf(stdout, "inkwell-editor %s\n", IW_APP_VERSION);
  fflush(stdout);
  return 0;
}

static int cli_error(Str msg) {
  attach_console_if_needed();
  if (msg.len()) fprintf(stderr, "editor: %.*s\n", (int)msg.len(), msg.ptr);
  print_usage(stderr);
  fflush(stderr);
  return 2;
}

// False for an argument the usage does not list; err explains why.
static bool parse_args(Slice<const char*> args, Options& o, String& err) {
  for (usize i = 0; i < args.len; i++) {
    const char* a = args[i];
#if IW_DEV
    const bool value = i + 1 < args.len;
#endif
    if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
      o.show_help = true;
      continue;
    }
    if (strcmp(a, "--version") == 0 || strcmp(a, "-v") == 0) {
      o.show_version = true;
      continue;
    }
#if IW_DEV
    if (const bench::Arg b = bench::parse_option(args, i, o.bench); b != bench::Arg::Other) {
      if (b == bench::Arg::Bad) {
        err.appendf("invalid option or value: %s", a);
        return false;
      }
      continue;
    }
    if (strcmp(a, "--plugins") == 0) {
      if (!value || !parse_plugin_set(cstr(args[++i]), &o.plugins)) {
        err.append("invalid value for --plugins (expected all or none)");
        return false;
      }
      continue;
    }
    if (strcmp(a, "--theme") == 0) {
      if (!value) {
        err.append("missing value for --theme (expected light or dark)");
        return false;
      }
      const char* v = args[++i];
      if (strcmp(v, "light") == 0) o.theme = ui::ThemeMode::Light;
      else if (strcmp(v, "dark") == 0) o.theme = ui::ThemeMode::Dark;
      else {
        err.appendf("invalid value for --theme: %s (expected light or dark)", v);
        return false;
      }
      o.has_theme = true;
      continue;
    }
#endif
    if (a[0] && a[0] != '-' && !o.path.len()) {
      o.path.append(cstr(a));
    } else if (a[0] == '-') {
      err.appendf("unknown option: %s", a);
      return false;
    } else {
      err.appendf("unexpected argument: %s", a);
      return false;
    }
  }
  return true;
}

// path made absolute against the current folder, without "." or ".." components (fs::read_file
// and fs::save_file take absolute paths): "notes.md" in C:\docs is "C:\docs\notes.md".
static void absolute_path(Str path, String& out) {
  out.clear();
#if IW_OS_WINDOWS
  ArenaScope scope(scratch());
  const u16* wide = pf::util::utf8_to_utf16(scratch(), path);
  if (wchar_t* full = wide ? _wfullpath(nullptr, (const wchar_t*)wide, 0) : nullptr) {
    out.append(pf::util::utf16_to_utf8(scratch(), (const u16*)full, wcslen(full)));
    free(full);
    return;
  }
  out.append(path);
#else
  String joined;
  if (!path.len() || path[0] != '/') {
    char cwd[4096];
    if (getcwd(cwd, sizeof cwd)) joined.append(cstr(cwd));
    joined.append('/');
  }
  joined.append(path);
  const Str s = joined.str();
  Array<Str> parts;
  for (usize i = 0; i < s.len();) {
    usize j = i;
    while (j < s.len() && s[j] != '/') ++j;
    const Str part = sub(s, i, j - i);
    if (part == Str("..")) {
      if (parts.len) parts.pop();
    } else if (part.len() && !(part == Str("."))) {
      parts.push(part);
    }
    i = j + 1;
  }
  for (const Str& part : parts) {
    out.append('/');
    out.append(part);
  }
  if (!out.len()) out.append('/');
#endif
}

#if IW_DEV
// Removes the bench's seeded file (base and platform/fs.h have no synchronous delete).
static void remove_file(Str path) {
  ArenaScope scope(scratch());
#if IW_OS_WINDOWS
  if (const u16* wide = pf::util::utf8_to_utf16(scratch(), path)) _wremove((const wchar_t*)wide);
#else
  char* z = arena_array<char>(scratch(), path.len() + 1);
  memcpy(z, path.ptr, path.len());
  z[path.len()] = 0;
  remove(z);
#endif
}

// The bench's window (bench.h run's Host): input through the window's event path, a frame as the
// window runs it with the GPU's work finished, the process's memory.
struct WindowHost {
  ui::AppWindow* win;
  bool backend_changed = false;

  u64 now() const { return time_ns(); }
  void send(const pf::Event& e) { win->on_event(win->window, e); }
  // A close answered during the frame (a message while a render thread waits) takes the surface.
  void frame() {
    if (backend_changed || !win->surface) return;
    gpu::Backend* b = win->surface->backend;
    win->rt.frame(b);
    if (!win->surface) return;
    gpu::surface_check(win->surface);
    if (win->surface->backend != b) backend_changed = true;
    else b->finish();
  }
  bool pending() { return win->rt.pending(); }
  bool alive() { return !backend_changed && pf::pump() && win->window && !backend_changed; }
  template<typename F> bool wait(F&& done, f64 seconds) {
    const u64 end = time_ns() + (u64)(seconds * 1e9);
    while (!done()) {
      if (!alive() || time_ns() > end) return false;
      if (pending()) frame();
      else sleep_ms(1);
    }
    return true;
  }
  pf::MemoryUsage memory() { return pf::memory_usage(); }
};

// Runs the bench on the shown window, writes its report to out and closes the window: 0, or 1 for
// a rejected run or a report that cannot be written. A backend replaced from inside a message pump
// (not only inside frame()) rejects the run too.
static int run_bench(ui::AppWindow* win, App* app, bench::Run& r, Str out) {
  if (win->surface->threaded) gpu::surface_join(win->surface);
  gpu::surface_attach(win->surface);
  win->rt.frame(win->surface->backend);
  if (win->surface) win->surface->backend->finish();
  gpu::Surface* surface = win->surface;
  if (!surface) {
    fprintf(stderr, "editor --bench: the window closed before the run\n");
    return 1;
  }
  WindowHost h{win};
  auto redraw = surface->options.changed;
  surface->options.changed = [&h, &redraw] {
    h.backend_changed = true;
    if (redraw) redraw();
  };
  gpu::surface_set_vsync(surface, false);
  r.gpu = surface->on_gpu;
  String report;
  int code = bench::run(h, app, r, report);
  if (win->surface == surface) surface->options.changed = redraw;  // a pump may have closed the window
  if (!file_write(out, report.str().ptr, report.len())) {
    fprintf(stderr, "editor --bench: cannot write %.*s\n", (int)out.len(), out.ptr);
    code = 1;
  }
  if (win->window) win->close();
  return code;
}
#endif

}  // namespace editor_app

int main(int argc, char** argv) {
  using namespace iw;
  using namespace editor_app;
#if IW_DEV
  const u64 main_ns = time_ns();
#endif
#if IW_DEBUG
  if (argc > 1 && strcmp(argv[1], "--screenshot") == 0) {
    ArenaScope scope(scratch());
    Array<const char*> args;
    if (!utf8_args(argc, argv, args) || !args.len) {
      fprintf(stderr, "editor --screenshot: cannot read the Unicode command line\n");
      return 2;
    }
    String err;
    const int rc = shots::command({args.data + 1, args.len - 1}, err);
    if (rc) fprintf(stderr, "editor --screenshot: %s\n", err.c_str());
    return rc;
  }
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--screenshot") == 0) {
      fprintf(stderr, "editor: --screenshot must come first; use editor --screenshot ROUTE OUT.png [options]\n");
      return 2;
    }
  }
#endif
#if IW_DEV
  // Set only by the executable capture tests: a capture that missed the dispatch above must not
  // open the window or read a file.
  if (getenv("IW_EDITOR_CAPTURE_ONLY_V1")) {
    fprintf(stderr, "editor: capture-only mode refused interactive startup; use --screenshot ROUTE OUT.png\n");
    return 3;
  }
#endif

  Options o;
  {
    ArenaScope scope(scratch());
    Array<const char*> args;
    if (!utf8_args(argc, argv, args)) return cli_error("cannot read the Unicode command line");
    String err;
    if (!parse_args(args.slice(), o, err)) return cli_error(err.str());
  }
  if (o.show_help) return print_help();
  if (o.show_version) return print_version();

  String file;
  if (o.path.len()) absolute_path(o.path.str(), file);
#if IW_DEV
  if (const char* err = bench::check(o.bench, o.path.len() != 0)) return cli_error(cstr(err));
  const bool bench = o.bench.out.len() != 0;
  bench::Run run;
  String bench_out, seed;
  if (bench) {
    absolute_path(o.bench.out.str(), bench_out);
    run.scenario = o.bench.scenario;
    run.plugins = o.plugins;
    if (!file.len()) {
      const u64 t = time_ns();
      if (!bench::write_seed(bench_out.str(), o.bench.blocks ? o.bench.blocks : bench::kBlocks, seed)) {
        fprintf(stderr, "editor --bench: cannot write %s\n", seed.c_str());
        return 1;
      }
      run.startup.seed = time_ns() - t;
      run.seeded = true;
      file.append(seed.str());
    }
  }
#endif

  if (!pf::init()) IW_PANIC("platform init failed");
#if IW_DEV
  run.startup.process = pf::process_start_time_ns();
  run.startup.main = main_ns;
#endif
  App* app = heap_new<App>();
  String settings_file;
#if IW_DEV
  if (!bench) {
    ArenaScope scope(scratch());
    settings_file.append(settings_path(scratch()));
    if (settings_file.len()) settings_load(settings_file.str(), &app->settings);
  }
  if (bench && run.scenario == bench::Scenario::Memory) run.path = file.str();
  else app->path.append(file.str());
  app->plugins = o.plugins;
#else
  {
    ArenaScope scope(scratch());
    settings_file.append(settings_path(scratch()));
    if (settings_file.len()) settings_load(settings_file.str(), &app->settings);
  }
  app->path.append(file.str());
#endif
  String title;
  title.append(name_of(app));
  title.append(" - Editor");

  text::FontCollection* fonts = create_editor_fonts();
  ui::AppWindow* win = heap_new<ui::AppWindow>(ui::RuntimeOptions{.fonts = fonts});
  win->rt.set_system_theme(pf::system_theme());
  if (app->settings.theme) win->rt.theme.set_row(*app->settings.theme);
  win->rt.theme.set_mode(app->settings.mode);
#if IW_DEV
  if (o.has_theme) win->rt.theme.set_mode(o.theme);
#endif
  const pf::WindowDesc desc = {.title = title.str(), .width = 1280, .height = 800, .min_width = 480, .min_height = 320,
                               .background = window_background(win->rt.theme), .title_bar = pf::TitleBar::Auto};
  gpu::SurfaceOptions so;
#if IW_DEV
  so.auto_attach = !bench;
#endif
  if (!win->open(desc, so)) IW_PANIC("cannot create the window");
  pf::window_set_drop_target(win->window, true);
#if IW_DEV
  if (bench) win->follow_visibility = false;
#endif
  app->host.set_title = [win](Str text) {
    if (win->window) pf::window_set_title(win->window, text);
  };
  app->host.close = [win] {
    if (win->window) pf::window_request_close(win->window);
  };
  app->host.file_dialog = [win](const pf::FileDialogDesc& d, Fn<void(const pf::FileDialogResult&)> done) {
    pf::FileDialogDesc desc = d;
    desc.parent = win->window;
    pf::file_dialog(desc, done);
  };
  app->host.open_url = [](Str url) {
    String safe;
    if (!validate_external_url(url, &safe)) return false;
    return pf::open_url(safe.str());
  };
  app->host.open_file = [](Str path) {
    if (media_is_unc(path) || media_is_blocked_executable(path)) return false;
    String file_url;
    if (!media_path_to_file_url(path, &file_url)) return false;
    return pf::open_url(file_url.str());
  };
  app->host.reveal_file = [](Str path) {
    return path.len() > 0 && !media_is_unc(path) && pf::reveal_path(path);
  };
  app->host.copy_text = [](Str text) { return pf::clipboard_write(pf::TransferData{.text = text}); };
  app->host.clipboard_write = [](const pf::TransferData& data) { return pf::clipboard_write(data); };
  app->host.clipboard_read = [](Arena& a, u32 formats, Slice<const Str> custom, pf::TransferData* out) {
    return pf::clipboard_read(a, out, (u8)formats, custom);
  };
  app->host.clipboard_formats = [] { return pf::clipboard_formats(); };
  app->host.clipboard_has = [](Str mime) { return pf::clipboard_has(mime); };
  if (settings_file.len()) {
    app->settings_file = move(settings_file);
    app->host.save_settings = [app](const EditorSettings& s) { settings_save(app->settings_file.str(), s); };
  }
  // Close button asks the app first (unsaved changes, save in flight); OS file drops open .md/.txt files.
  win->on_event_first = [app, win](const pf::Event& e) {
    if (e.kind == pf::EventKind::Close) return !request_close(app);
    pf::DropEffect effect = pf::DropNone;
    if (handle_drop_event(app, e, &effect)) {
      if (win->window && (e.kind == pf::EventKind::DragEnter || e.kind == pf::EventKind::DragOver ||
                          e.kind == pf::EventKind::Drop))
        pf::window_set_drop_effect(win->window, effect);
      return true;
    }
    return false;
  };
  win->rt.mount(EditorApp, EditorAppProps{app});
  start(app);
  // The first frame shows the document: wait for the read a little (a slow volume does not hold the
  // window back for long; the document comes in when the read ends).
  {
#if IW_DEV
    const u64 wait_ms = bench ? 60000 : 200;
#else
    const u64 wait_ms = 200;
#endif
    const u64 until = time_ns() + wait_ms * 1000000ull;
    while (app->loading && time_ns() < until) {
      pf::pump();
      sleep_ms(1);
    }
  }
#if IW_DEV
  pf::ShowTiming shown;
  win->show(&shown);
  run.startup.shown = shown.shown;
  const int code = bench ? run_bench(win, app, run, bench_out.str()) : pf::run();
#else
  win->show();
  const int code = pf::run();
#endif
  // A save, export, or page creation still in flight (the system ended the loop) finishes first.
  while (app->saving || app->exporting || app->creating_page) {
    if (!pf::pump()) break;
    sleep_ms(1);
  }
  stop(app);
  {
    const u64 until = time_ns() + 2000 * 1000000ull;
    while ((!fs::idle() || app->dialog) && time_ns() < until) {
      pf::pump();
      sleep_ms(1);
    }
  }
  heap_delete(win);
  text::fonts_destroy(fonts);
  heap_delete(app);
#if IW_DEV
  if (seed.len()) remove_file(seed.str());
#endif
  return code;
}

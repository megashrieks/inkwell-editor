#pragma once
// Persisted user settings for Inkwell Editor: theme ID, Light/Dark/System mode, and Recent Files.
// Stored as UTF-8 key=value lines in the platform config directory
// (<Config>/inkwell-editor/settings.txt).
#include "base/base.h"
#include "platform/fs.h"
#include "platform/platform.h"
#include "ui/theme.h"

#if IW_OS_WINDOWS
#include <windows.h>
#else
#include <stdio.h>
#include <unistd.h>
#endif

namespace editor_app {

inline constexpr u32 kMaxRecentFiles = 10;

struct EditorSettings {
  const ui::ThemeRow* theme = nullptr;  // default: ui::themes()[0] (Inkwell)
  ui::ThemeMode mode = ui::ThemeMode::System;
  Array<String> recent;  // MRU-ordered normalized file paths, capped at kMaxRecentFiles

  EditorSettings() = default;
  EditorSettings(EditorSettings&&) = default;
  EditorSettings& operator=(EditorSettings&&) = default;
  EditorSettings(const EditorSettings& o) : theme(o.theme), mode(o.mode) {
    recent.reserve(o.recent.len);
    for (const String& p : o.recent) recent.push(String(p.str()));
  }
  EditorSettings& operator=(const EditorSettings& o) {
    if (this != &o) {
      theme = o.theme;
      mode = o.mode;
      recent.clear();
      recent.reserve(o.recent.len);
      for (const String& p : o.recent) recent.push(String(p.str()));
    }
    return *this;
  }
};

inline EditorSettings settings_default() {
  EditorSettings s;
  Slice<const ui::ThemeRow> all = ui::themes();
  s.theme = all.len ? &all[0] : nullptr;
  s.mode = ui::ThemeMode::System;
  return s;
}

// Normalizes separators and strips redundant trailing slashes while preserving roots and UNC prefixes.
inline void settings_normalize_path(Str raw, String& out) {
  out.clear();
  if (!raw.len()) return;
#if IW_OS_WINDOWS
  constexpr char kSep = '\\';
  auto is_sep = [](char c) { return c == '/' || c == '\\'; };
  const bool unc = raw.len() >= 2 && is_sep(raw[0]) && is_sep(raw[1]);
  usize i = 0;
  if (unc) {
    out.append("\\\\");
    i = 2;
    while (i < raw.len() && is_sep(raw[i])) ++i;
  }
  bool prev_sep = false;
  for (; i < raw.len(); ++i) {
    if (is_sep(raw[i])) {
      if (!prev_sep) out.append(kSep);
      prev_sep = true;
    } else {
      out.append(raw[i]);
      prev_sep = false;
    }
  }
  usize trimmed = out.len();
  while (trimmed > 1 && out.str()[trimmed - 1] == kSep) {
    if (trimmed == 2 && unc) break;
    if (trimmed == 3 && out.str()[1] == ':') break;
    --trimmed;
  }
  if (trimmed < out.len()) {
    out.buf.len = trimmed + 1;
    out.buf[trimmed] = '\0';
  }
#else
  constexpr char kSep = '/';
  bool prev_sep = false;
  for (usize i = 0; i < raw.len(); ++i) {
    if (raw[i] == kSep) {
      if (!prev_sep) out.append(kSep);
      prev_sep = true;
    } else {
      out.append(raw[i]);
      prev_sep = false;
    }
  }
  usize trimmed = out.len();
  while (trimmed > 1 && out.str()[trimmed - 1] == kSep) --trimmed;
  if (trimmed < out.len()) {
    out.buf.len = trimmed + 1;
    out.buf[trimmed] = '\0';
  }
#endif
}

inline bool settings_same_path(Str a, Str b) {
  if (a.len() != b.len()) return false;
#if IW_OS_WINDOWS
  for (usize i = 0; i < a.len(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
#else
  return a == b;
#endif
}

// Moves path to the front of recent (deduplicated and capped at kMaxRecentFiles).
// Returns true when recent changed.
inline bool settings_add_recent(EditorSettings* s, Str path) {
  if (!s || !path.len()) return false;
  String norm;
  settings_normalize_path(path, norm);
  if (!norm.len()) return false;
  if (s->recent.len && settings_same_path(s->recent[0].str(), norm.str())) return false;
  Array<String> next;
  next.reserve(min(s->recent.len + 1, kMaxRecentFiles));
  next.push(move(norm));
  for (String& existing : s->recent) {
    if (next.len >= kMaxRecentFiles) break;
    if (settings_same_path(existing.str(), next[0].str())) continue;
    next.push(move(existing));
  }
  s->recent = move(next);
  return true;
}

inline bool settings_clear_recent(EditorSettings* s) {
  if (!s || !s->recent.len) return false;
  s->recent.clear();
  return true;
}

// The config file path (<Config>/inkwell-editor/settings.txt), allocated in a.
inline Str settings_path(Arena& a) {
  const Str config = platform::known_folder(a, platform::Folder::Config);
  if (!config.len()) return {};
  const Str dir = fs::path_join(a, config, "inkwell-editor");
  return dir.len() ? fs::path_join(a, dir, "settings.txt") : Str();
}

inline int settings_hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Percent-encodes control bytes, CR/LF, and '%' so any UTF-8 value fits on one line.
inline void settings_encode_value(Str value, String& out) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  for (char ch : value) {
    const u8 c = (u8)ch;
    if (c < 0x20 || c == '%' || c == 0x7F) {
      out.append('%');
      out.append(kHex[c >> 4]);
      out.append(kHex[c & 0x0F]);
    } else {
      out.append(ch);
    }
  }
}

// Decodes percent-encoded settings values. Rejects NUL (%00) and ASCII control bytes.
inline bool settings_decode_value(Str encoded, String& out) {
  out.clear();
  for (usize i = 0; i < encoded.len(); ++i) {
    u8 b = (u8)encoded[i];
    if (b == '%' && i + 2 < encoded.len()) {
      const int hi = settings_hex_value(encoded[i + 1]);
      const int lo = settings_hex_value(encoded[i + 2]);
      if (hi >= 0 && lo >= 0) {
        b = (u8)((hi << 4) | lo);
        i += 2;
      }
    }
    if (b < 0x20 || b == 0x7F) {
      out.clear();
      return false;
    }
    out.append((char)b);
  }
  return true;
}

// Parses settings text into out (preserving defaults for missing or invalid keys).
inline void settings_parse(Str text, EditorSettings* out) {
  if (!out) return;
  *out = settings_default();
  String decoded;
  usize i = 0;
  if (text.len() >= 3 && (u8)text[0] == 0xEF && (u8)text[1] == 0xBB && (u8)text[2] == 0xBF) i = 3;
  while (i < text.len()) {
    usize end = i;
    while (end < text.len() && text[end] != '\n') ++end;
    usize line_end = end;
    if (line_end > i && text[line_end - 1] == '\r') --line_end;
    const Str line = sub(text, i, line_end - i);
    i = end < text.len() ? end + 1 : end;
    if (!line.len() || line[0] == '#') continue;
    usize eq = 0;
    while (eq < line.len() && line[eq] != '=') ++eq;
    if (eq == 0 || eq >= line.len()) continue;
    const Str key = sub(line, 0, eq);
    const Str raw = sub(line, eq + 1);
    if (!settings_decode_value(raw, decoded)) continue;
    if (key == Str("theme")) {
      if (const ui::ThemeRow* row = ui::theme_find(decoded.str())) out->theme = row;
    } else if (key == Str("mode")) {
      ui::ThemeMode mode = ui::ThemeMode::System;
      if (ui::theme_mode_parse(decoded.str(), &mode)) out->mode = mode;
    } else if (key == Str("recent")) {
      if (out->recent.len >= kMaxRecentFiles) continue;
      String norm;
      settings_normalize_path(decoded.str(), norm);
      if (!norm.len()) continue;
      bool dup = false;
      for (const String& existing : out->recent) {
        if (settings_same_path(existing.str(), norm.str())) {
          dup = true;
          break;
        }
      }
      if (!dup) out->recent.push(move(norm));
    }
  }
}

inline void settings_format(const EditorSettings& s, String& out) {
  out.clear();
  if (s.theme && s.theme->id) {
    out.append("theme=");
    settings_encode_value(cstr(s.theme->id), out);
    out.append('\n');
  }
  out.append("mode=");
  out.append(ui::theme_mode_name(s.mode));
  out.append('\n');
  const usize count = min(s.recent.len, kMaxRecentFiles);
  for (usize i = 0; i < count; ++i) {
    if (!s.recent[i].len()) continue;
    out.append("recent=");
    settings_encode_value(s.recent[i].str(), out);
    out.append('\n');
  }
}

inline bool settings_load(Str path, EditorSettings* out) {
  if (!out) return false;
  *out = settings_default();
  if (!path.len()) return false;
  Array<u8> bytes;
  if (!file_read(path, &bytes)) return false;
  settings_parse(Str{(const char*)bytes.data, bytes.len}, out);
  return true;
}

inline bool settings_save(Str path, const EditorSettings& s) {
  if (!path.len()) return false;
  const Str parent = fs::path_parent(path);
  if (parent.len() && !dir_create(parent)) return false;
  String text;
  settings_format(s, text);

  static u64 s_tmp_seq = 0;
  String tmp;
  tmp.append(path);
#if IW_OS_WINDOWS
  tmp.appendf(".tmp.%lu.%llu", (unsigned long)GetCurrentProcessId(), (unsigned long long)(++s_tmp_seq));
#else
  tmp.appendf(".tmp.%lu.%llu", (unsigned long)getpid(), (unsigned long long)(++s_tmp_seq));
#endif
  if (!fs::write_file(tmp.str(), Slice<const u8>{(const u8*)text.c_str(), text.len()})) {
    ArenaScope scope(scratch());
#if IW_OS_WINDOWS
    DeleteFileW(utf8_to_wide(scratch(), tmp.str()));
#else
    ::unlink(tmp.c_str());
#endif
    return false;
  }

  ArenaScope scope(scratch());
#if IW_OS_WINDOWS
  const wchar_t* wtmp = utf8_to_wide(scratch(), tmp.str());
  const wchar_t* wdst = utf8_to_wide(scratch(), path);
  if (!MoveFileExW(wtmp, wdst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(wtmp);
    return false;
  }
  return true;
#else
  String dst_z(path);
  if (::rename(tmp.c_str(), dst_z.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
#endif
}

}  // namespace editor_app

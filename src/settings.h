#pragma once
// Persisted user settings for Inkwell Editor: theme ID and Light/Dark/System mode.
// Stored as UTF-8 key=value lines in the platform config directory
// (<Config>/inkwell-editor/settings.txt, matching inkwell-files conventions).
#include "base/base.h"
#include "platform/fs.h"
#include "platform/platform.h"
#include "ui/theme.h"

namespace editor_app {

struct EditorSettings {
  const ui::ThemeRow* theme = nullptr;  // default: ui::themes()[0] (Inkwell)
  ui::ThemeMode mode = ui::ThemeMode::System;
};

inline EditorSettings settings_default() {
  EditorSettings s;
  Slice<const ui::ThemeRow> all = ui::themes();
  s.theme = all.len ? &all[0] : nullptr;
  s.mode = ui::ThemeMode::System;
  return s;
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

inline void settings_decode_value(Str encoded, String& out) {
  out.clear();
  for (usize i = 0; i < encoded.len(); ++i) {
    if (encoded[i] == '%' && i + 2 < encoded.len()) {
      const int hi = settings_hex_value(encoded[i + 1]);
      const int lo = settings_hex_value(encoded[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.append((char)((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    out.append(encoded[i]);
  }
}

// Parses settings text into out (preserving defaults for missing or invalid keys).
inline void settings_parse(Str text, EditorSettings* out) {
  if (!out) return;
  *out = settings_default();
  String decoded;
  usize i = 0;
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
    settings_decode_value(raw, decoded);
    if (key == Str("theme")) {
      if (const ui::ThemeRow* row = ui::theme_find(decoded.str())) out->theme = row;
    } else if (key == Str("mode")) {
      ui::ThemeMode mode = ui::ThemeMode::System;
      if (ui::theme_mode_parse(decoded.str(), &mode)) out->mode = mode;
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
  return fs::write_file(path, Slice<const u8>{(const u8*)text.c_str(), text.len()});
}

}  // namespace editor_app

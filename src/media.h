#pragma once
// Cross-platform helpers for image and attachment blocks: path resolution against the open
// document's folder, portable relative path storage, file stat/size/MIME inspection, human-readable
// byte formatting, attribute parsing/sanitization, and file:// URL encoding.
#include "base/base.h"
#include "model/model.h"
#include "platform/fs.h"

#include <math.h>
#include <sys/stat.h>
#if IW_OS_WINDOWS
#include <wchar.h>
#endif

namespace editor_app {

using namespace iw;

inline char media_ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

inline bool media_ascii_alpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

inline bool media_ascii_alnum(char c) { return media_ascii_alpha(c) || (c >= '0' && c <= '9'); }

inline bool media_ends_with_ci(Str s, Str suffix) {
  if (s.len() < suffix.len()) return false;
  const usize off = s.len() - suffix.len();
  for (usize i = 0; i < suffix.len(); ++i) {
    if (media_ascii_lower(s[off + i]) != media_ascii_lower(suffix[i])) return false;
  }
  return true;
}

inline bool media_starts_with_ci(Str s, Str prefix) {
  if (s.len() < prefix.len()) return false;
  for (usize i = 0; i < prefix.len(); ++i) {
    if (media_ascii_lower(s[i]) != media_ascii_lower(prefix[i])) return false;
  }
  return true;
}

inline bool media_is_sep(char c) { return c == '/' || c == '\\'; }

// True for "C:\..." or "C:/..." (a Windows drive path, NOT a URL scheme).
inline bool media_is_windows_drive(Str s) {
  return s.len() >= 3 && media_ascii_alpha(s[0]) && s[1] == ':' && media_is_sep(s[2]);
}

inline bool media_is_unc(Str s) { return s.len() >= 2 && media_is_sep(s[0]) && media_is_sep(s[1]); }

// True when s begins with an RFC 3986 URI scheme ("http:", "https:", "data:", "javascript:", ...),
// excluding single-letter Windows drive prefixes ("C:\...").
inline bool media_has_url_scheme(Str s) {
  if (s.len() < 2 || !media_ascii_alpha(s[0])) return false;
  if (s.len() >= 2 && s[1] == ':') return false;  // single-letter drive prefix
  for (usize i = 1; i < s.len(); ++i) {
    const char c = s[i];
    if (c == ':') return true;
    if (!media_ascii_alnum(c) && c != '+' && c != '-' && c != '.') return false;
  }
  return false;
}

// True when s contains ':' before any path separator, query, or fragment, excluding Windows
// drive roots ("C:\..." or "C:/..."). Catches RFC 3986 schemes and malformed scheme prefixes.
inline bool media_has_scheme_prefix(Str s) {
  if (media_is_windows_drive(s)) return false;
  for (usize i = 0; i < s.len(); ++i) {
    const char c = s[i];
    if (c == '/' || c == '\\' || c == '?' || c == '#') return false;
    if (c == ':') return i > 0;
  }
  return false;
}

inline bool media_is_remote_http_url(Str s) {
  return media_starts_with_ci(s, "http://") || media_starts_with_ci(s, "https://");
}

inline bool media_is_absolute_path(Str s) {
  if (!s.len()) return false;
  if (media_is_windows_drive(s) || media_is_unc(s)) return true;
  return media_is_sep(s[0]);
}

inline bool media_has_control_chars(Str s) {
  for (usize i = 0; i < s.len(); ++i) {
    const unsigned char c = (unsigned char)s[i];
    if (c <= 0x1F || c == 0x7F) return true;
  }
  return false;
}

inline Str media_trim_ascii(Str s) {
  usize a = 0, b = s.len();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return sub(s, a, b - a);
}

// Strips CR/LF so single-line Markdown labels (![alt], [name]) always serialize cleanly.
inline void media_sanitize_inline(Str raw, String& out) {
  out.clear();
  for (usize i = 0; i < raw.len(); ++i) {
    const char c = raw[i];
    if (c == '\r' || c == '\n') continue;
    out.append(c);
  }
}

// Normalizes a local filesystem path, collapsing ".", "..", and redundant separators.
// Rejects UNC / network-share paths ("\\host\share", "//host/share") to prevent outbound SMB I/O.
// Uses sep ('/' for portable Markdown storage, fs::kSeparator for OS calls).
inline bool media_normalize_path(Str raw, char sep, String* out) {
  if (!out || !raw.len() || media_has_control_chars(raw) || media_is_unc(raw)) return false;
  String root;
  usize pos = 0;
  bool is_abs = false;
  if (media_is_windows_drive(raw)) {
    root.append(raw[0]);
    root.append(':');
    root.append(sep);
    pos = 3;
    is_abs = true;
  } else if (media_is_sep(raw[0])) {
    root.append(sep);
    pos = 1;
    is_abs = true;
  }

  Array<Str> segs;
  while (pos < raw.len()) {
    while (pos < raw.len() && media_is_sep(raw[pos])) ++pos;
    if (pos >= raw.len()) break;
    const usize start = pos;
    while (pos < raw.len() && !media_is_sep(raw[pos])) ++pos;
    const Str seg = sub(raw, start, pos - start);
    if (seg == Str(".")) continue;
    if (seg == Str("..")) {
      if (segs.len && segs[segs.len - 1] != Str("..")) segs.pop();
      else if (!is_abs) segs.push(seg);
      continue;
    }
    segs.push(seg);
  }

  out->clear();
  out->append(root.str());
  for (usize i = 0; i < segs.len; ++i) {
    if (i > 0) out->append(sep);
    out->append(segs[i]);
  }
  if (!out->len()) out->append('.');
  return true;
}

inline int media_hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Decodes %XX escapes into out; returns true when at least one escape was decoded without
// NUL/control bytes. Sets *had_control_out to true when any %00..%1F or %7F escape is present.
inline bool media_percent_decode(Str raw, String* out, bool* had_control_out = nullptr) {
  if (had_control_out) *had_control_out = false;
  if (!out) return false;
  out->clear();
  bool changed = false;
  for (usize i = 0; i < raw.len(); ++i) {
    if (raw[i] == '%' && i + 2 < raw.len()) {
      const int hi = media_hex_val(raw[i + 1]);
      const int lo = media_hex_val(raw[i + 2]);
      if (hi >= 0 && lo >= 0) {
        const unsigned char b = (unsigned char)((hi << 4) | lo);
        if (b <= 0x1F || b == 0x7F) {
          if (had_control_out) *had_control_out = true;
          return false;
        }
        out->append((char)b);
        i += 2;
        changed = true;
        continue;
      }
    }
    out->append(raw[i]);
  }
  return changed;
}

#if IW_OS_WINDOWS
// Decodes valid UTF-8 to NUL-terminated UTF-16 without including <windows.h>.
inline bool media_utf8_to_wide(Str s, Array<wchar_t>* out) {
  out->clear();
  out->reserve((u32)s.len() + 1);
  usize i = 0;
  while (i < s.len()) {
    const u8 b0 = (u8)s[i++];
    u32 cp = 0;
    if (b0 < 0x80) {
      cp = b0;
    } else if ((b0 & 0xE0) == 0xC0) {
      if (i >= s.len()) return false;
      const u8 b1 = (u8)s[i++];
      if ((b1 & 0xC0) != 0x80) return false;
      cp = ((u32)(b0 & 0x1F) << 6) | (u32)(b1 & 0x3F);
      if (cp < 0x80) return false;
    } else if ((b0 & 0xF0) == 0xE0) {
      if (i + 1 >= s.len()) return false;
      const u8 b1 = (u8)s[i++];
      const u8 b2 = (u8)s[i++];
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
      cp = ((u32)(b0 & 0x0F) << 12) | ((u32)(b1 & 0x3F) << 6) | (u32)(b2 & 0x3F);
      if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    } else if ((b0 & 0xF8) == 0xF0) {
      if (i + 2 >= s.len()) return false;
      const u8 b1 = (u8)s[i++];
      const u8 b2 = (u8)s[i++];
      const u8 b3 = (u8)s[i++];
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
      cp = ((u32)(b0 & 0x07) << 18) | ((u32)(b1 & 0x3F) << 12) | ((u32)(b2 & 0x3F) << 6) | (u32)(b3 & 0x3F);
      if (cp < 0x10000 || cp > 0x10FFFF) return false;
    } else {
      return false;
    }
    if (cp <= 0xFFFF) {
      out->push((wchar_t)cp);
    } else {
      cp -= 0x10000;
      out->push((wchar_t)(0xD800 + (cp >> 10)));
      out->push((wchar_t)(0xDC00 + (cp & 0x3FF)));
    }
  }
  out->push(0);
  return true;
}
#endif

// Returns true when raw is a UNC/protocol-relative path (or decodes to one after up to 4
// percent-decoding passes with ASCII whitespace trimming), or contains percent-encoded ASCII
// control bytes (%00..%1F, %7F) so URL/path validators fail closed.
inline bool media_is_unc_or_decoded(Str raw) {
  const Str s = media_trim_ascii(raw);
  if (media_is_unc(s)) return true;
  if (find(s, '%') < 0) return false;
  String cur;
  cur.append(s);
  String next;
  for (int pass = 0; pass < 4; ++pass) {
    if (find(cur.str(), '%') < 0) break;
    bool had_ctrl = false;
    const bool changed = media_percent_decode(cur.str(), &next, &had_ctrl);
    if (had_ctrl) return true;
    if (!changed) break;
    const Str trimmed = media_trim_ascii(next.str());
    if (media_is_unc(trimmed)) return true;
    cur.clear();
    cur.append(trimmed);
  }
  return false;
}

// Inspects a local filesystem path cross-platform. Rejects UNC / network-share paths to prevent
// outbound SMB I/O. Returns true when path exists as a regular file or directory.
inline bool media_stat_file(Str path, i64* size_out = nullptr, bool* is_dir_out = nullptr) {
  if (size_out) *size_out = -1;
  if (is_dir_out) *is_dir_out = false;
  if (!path.len() || media_has_control_chars(path) || media_is_unc(path)) return false;
#if IW_OS_WINDOWS
  Array<wchar_t> w;
  if (!media_utf8_to_wide(path, &w)) return false;
  struct _stat64 st{};
  if (_wstat64(w.data, &st) != 0) return false;
  if ((st.st_mode & _S_IFDIR) != 0) {
    if (is_dir_out) *is_dir_out = true;
    return true;
  }
  if ((st.st_mode & _S_IFREG) == 0) return false;
  if (size_out) *size_out = (i64)st.st_size;
  return true;
#else
  String z;
  z.append(path);
  struct stat st;
  if (stat(z.c_str(), &st) != 0) return false;
  if (S_ISDIR(st.st_mode)) {
    if (is_dir_out) *is_dir_out = true;
    return true;
  }
  if (!S_ISREG(st.st_mode)) return false;
  if (size_out) *size_out = (i64)st.st_size;
  return true;
#endif
}

// Resolves a document image src or attachment href against doc_dir into an OS-native local path.
// Rejects empty sources, URLs with schemes, UNC/network-share paths, or relative paths without doc_dir.
inline bool media_resolve_path(Str doc_dir, Str raw_src, String* out) {
  if (!out) return false;
  out->clear();
  const Str src = media_trim_ascii(raw_src);
  if (!src.len() || media_has_control_chars(src) || media_has_scheme_prefix(src) || media_has_url_scheme(src) ||
      media_is_unc_or_decoded(src))
    return false;

  const auto build_one = [&](Str candidate, String* dest) -> bool {
    if (media_is_unc_or_decoded(candidate) || media_has_scheme_prefix(candidate) || media_has_url_scheme(candidate))
      return false;
    if (media_is_absolute_path(candidate)) return media_normalize_path(candidate, fs::kSeparator, dest);
    if (!doc_dir.len() || media_is_unc_or_decoded(doc_dir)) return false;
    String joined;
    joined.append(doc_dir);
    if (!media_is_sep(doc_dir[doc_dir.len() - 1])) joined.append(fs::kSeparator);
    joined.append(candidate);
    return media_normalize_path(joined.str(), fs::kSeparator, dest);
  };

  if (!build_one(src, out)) return false;
  // If the literal path does not exist and contains %XX escapes (common in Markdown URLs), try decoded.
  bool is_dir = false;
  if (!media_stat_file(out->str(), nullptr, &is_dir) && find(src, '%') >= 0) {
    String decoded;
    if (media_percent_decode(src, &decoded)) {
      String alt_path;
      if (build_one(decoded.str(), &alt_path) && media_stat_file(alt_path.str(), nullptr, &is_dir)) {
        *out = move(alt_path);
      }
    }
  }
  return true;
}

inline bool media_path_eq(Str a, Str b) {
  if (a.len() != b.len()) return false;
#if IW_OS_WINDOWS || IW_OS_MACOS
  for (usize i = 0; i < a.len(); ++i)
    if (media_ascii_lower(a[i]) != media_ascii_lower(b[i])) return false;
  return true;
#else
  return a == b;
#endif
}

// Converts an absolute picked/dropped file path into a clean portable forward-slash path for
// Markdown storage: relative when inside doc_dir, normalized path otherwise.
inline bool media_make_stored_path(Str doc_dir, Str picked_path, String* out) {
  if (!out) return false;
  out->clear();
  String norm_file;
  if (!media_normalize_path(picked_path, '/', &norm_file)) return false;
  if (doc_dir.len()) {
    String norm_dir;
    if (media_normalize_path(doc_dir, '/', &norm_dir)) {
      Str dir = norm_dir.str();
      while (dir.len() > 1 && dir[dir.len() - 1] == '/' && !(dir.len() == 3 && dir[1] == ':'))
        dir = sub(dir, 0, dir.len() - 1);
      const Str file = norm_file.str();
      const bool dir_ends_slash = dir.len() && dir[dir.len() - 1] == '/';
      if (file.len() > dir.len() && media_path_eq(sub(file, 0, dir.len()), dir) &&
          (dir_ends_slash || file[dir.len()] == '/')) {
        const usize start = dir_ends_slash ? dir.len() : dir.len() + 1;
        out->append(sub(file, start));
        return true;
      }
    }
  }
  *out = move(norm_file);
  return true;
}

// Matches formats supported by Inkwell's image codec (PNG and JPEG).
inline bool media_is_image_file(Str path) {
  const Str name = fs::path_name(path);
  if (!name.len()) return false;
  return (media_ends_with_ci(name, ".png") && name.len() > 4) ||
         (media_ends_with_ci(name, ".jpg") && name.len() > 4) ||
         (media_ends_with_ci(name, ".jpeg") && name.len() > 5);
}

// True for executable, script, installer, or shortcut file types that must not be launched
// directly from an attachment card Open action.
inline bool media_is_blocked_executable(Str path) {
  Str name = fs::path_name(path);
  while (name.len() && (name[name.len() - 1] == ' ' || name[name.len() - 1] == '.'))
    name = sub(name, 0, name.len() - 1);
  if (!name.len()) return false;
  static const Str kBlockedExts[] = {
      ".exe", ".com", ".bat",     ".cmd", ".ps1", ".psm1",    ".vbs",     ".vbe", ".js",  ".jse",     ".wsf",
      ".wsh", ".msi", ".msp",     ".scr", ".pif", ".lnk",     ".hta",     ".cpl", ".reg", ".inf",     ".sh",
      ".bash", ".zsh", ".command", ".app", ".pkg", ".dmg",     ".appimage", ".desktop", ".jar",
  };
  for (usize i = 0; i < IW_COUNT(kBlockedExts); ++i) {
    if (media_ends_with_ci(name, kBlockedExts[i])) return true;
  }
  return false;
}

// True when raw is a safe raster data:image/* URI (excludes SVG and non-image data URIs).
inline bool media_is_safe_data_image_uri(Str raw) {
  const Str s = media_trim_ascii(raw);
  if (!s.len() || media_has_control_chars(s)) return false;
  static const Str kSafeDataImages[] = {
      "data:image/png;", "data:image/jpeg;", "data:image/jpg;",  "data:image/gif;",
      "data:image/webp;", "data:image/bmp;", "data:image/avif;",
  };
  for (usize i = 0; i < IW_COUNT(kSafeDataImages); ++i) {
    if (media_starts_with_ci(s, kSafeDataImages[i])) return true;
  }
  return false;
}

// True when a URL or local path is safe to emit in standalone HTML export for image[src] or
// attachment[href]. Rejects javascript:, vbscript:, file:, UNC/protocol-relative paths, control
// characters, and unsafe data: URIs (allowing only raster data:image/* for images).
inline bool media_is_safe_export_url(Str raw, bool allow_data_image) {
  const Str s = media_trim_ascii(raw);
  if (!s.len()) return true;
  if (media_has_control_chars(s) || media_is_unc_or_decoded(s)) return false;
  if (media_has_scheme_prefix(s) || media_has_url_scheme(s)) {
    if (media_is_remote_http_url(s)) return true;
    if (allow_data_image && media_is_safe_data_image_uri(s)) return true;
    return false;
  }
  return true;
}

inline Str media_mime_for_path(Str path) {
  const Str name = fs::path_name(path);
  if (!name.len()) return {};
  if (media_ends_with_ci(name, ".png")) return "image/png";
  if (media_ends_with_ci(name, ".jpg") || media_ends_with_ci(name, ".jpeg")) return "image/jpeg";
  if (media_ends_with_ci(name, ".gif")) return "image/gif";
  if (media_ends_with_ci(name, ".webp")) return "image/webp";
  if (media_ends_with_ci(name, ".bmp")) return "image/bmp";
  if (media_ends_with_ci(name, ".svg")) return "image/svg+xml";
  if (media_ends_with_ci(name, ".pdf")) return "application/pdf";
  if (media_ends_with_ci(name, ".zip")) return "application/zip";
  if (media_ends_with_ci(name, ".gz") || media_ends_with_ci(name, ".tgz")) return "application/gzip";
  if (media_ends_with_ci(name, ".tar")) return "application/x-tar";
  if (media_ends_with_ci(name, ".json")) return "application/json";
  if (media_ends_with_ci(name, ".csv")) return "text/csv";
  if (media_ends_with_ci(name, ".xml")) return "application/xml";
  if (media_ends_with_ci(name, ".html") || media_ends_with_ci(name, ".htm")) return "text/html";
  if (media_ends_with_ci(name, ".md") || media_ends_with_ci(name, ".markdown")) return "text/markdown";
  if (media_ends_with_ci(name, ".txt")) return "text/plain";
  if (media_ends_with_ci(name, ".mp3")) return "audio/mpeg";
  if (media_ends_with_ci(name, ".wav")) return "audio/wav";
  if (media_ends_with_ci(name, ".mp4")) return "video/mp4";
  if (media_ends_with_ci(name, ".docx"))
    return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
  if (media_ends_with_ci(name, ".xlsx")) return "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
  if (media_ends_with_ci(name, ".pptx"))
    return "application/vnd.openxmlformats-officedocument.presentationml.presentation";
  return {};
}

// Extracts the stem from a file name ("diagram.png" -> "diagram").
inline Str media_file_stem(Str name) {
  const Str base = fs::path_name(name);
  if (!base.len()) return {};
  usize dot = base.len();
  for (usize i = base.len(); i > 0; --i) {
    if (base[i - 1] == '.') {
      dot = i - 1;
      break;
    }
  }
  return dot > 0 ? sub(base, 0, dot) : base;
}

// Formats a byte count into a human-readable label ("420 B", "12.4 KB", "3.2 MB", "1.4 GB").
inline void media_format_size(i64 bytes, String& out) {
  out.clear();
  if (bytes < 0) return;
  if (bytes < 1024) {
    out.appendf("%lld B", (long long)bytes);
    return;
  }
  static const char* const kUnits[] = {"KB", "MB", "GB", "TB"};
  f64 val = (f64)bytes / 1024.0;
  usize unit = 0;
  while (val >= 1024.0 && unit + 1 < IW_COUNT(kUnits)) {
    val /= 1024.0;
    ++unit;
  }
  const f64 tenths = floor(val * 10.0 + 0.5) / 10.0;
  if (tenths >= 100.0 || fabs(tenths - floor(tenths)) < 0.05) {
    out.appendf("%.0f %s", tenths, kUnits[unit]);
  } else {
    out.appendf("%.1f %s", tenths, kUnits[unit]);
  }
}

// Parses an image node's width attribute (number or numeric/px string) into positive CSS px, or 0.
inline f32 media_parse_width_px(const model::Value& v) {
  if (v.kind == model::ValueKind::Number) {
    const f64 n = v.num;
    if (n > 0.0 && n == n && n < 100000.0) return (f32)n;
    return 0.0f;
  }
  if (v.kind == model::ValueKind::String) {
    const Str s = media_trim_ascii(v.str());
    if (!s.len()) return 0.0f;
    usize i = 0;
    f64 val = 0.0;
    bool has_digit = false;
    while (i < s.len() && s[i] >= '0' && s[i] <= '9') {
      val = val * 10.0 + (f64)(s[i] - '0');
      has_digit = true;
      ++i;
    }
    if (i < s.len() && s[i] == '.') {
      ++i;
      f64 frac = 0.1;
      while (i < s.len() && s[i] >= '0' && s[i] <= '9') {
        val += (f64)(s[i] - '0') * frac;
        frac *= 0.1;
        has_digit = true;
        ++i;
      }
    }
    if (!has_digit || val <= 0.0 || val >= 100000.0) return 0.0f;
    const Str rest = sub(s, i);
    if (rest.empty() || (media_starts_with_ci(rest, "px") && rest.len() == 2)) return (f32)val;
  }
  return 0.0f;
}

// Validates a user-entered image or attachment path/URL from the insert dialog.
// Allows safe local paths (relative or absolute) and http:// / https:// URLs; rejects control
// characters, UNC/network-share paths, and unsafe URL schemes (javascript:, vbscript:, data:, file:, ...).
inline bool media_validate_insert_src(Str raw, String* out, String* err_out = nullptr) {
  if (err_out) err_out->clear();
  const Str s = media_trim_ascii(raw);
  if (!s.len()) {
    if (err_out) err_out->append("Enter a file path or URL");
    return false;
  }
  if (s.len() > 4096 || media_has_control_chars(s)) {
    if (err_out) err_out->append("Invalid characters in path or URL");
    return false;
  }
  if (media_is_unc_or_decoded(s)) {
    if (err_out) err_out->append("Network share paths are not allowed");
    return false;
  }
  if (media_has_scheme_prefix(s) || media_has_url_scheme(s)) {
    if (!media_is_remote_http_url(s)) {
      if (err_out) err_out->append("Only local paths and http(s) URLs are allowed");
      return false;
    }
    // Reject whitespace inside URLs.
    for (usize i = 0; i < s.len(); ++i) {
      if (s[i] == ' ' || s[i] == '\t') {
        if (err_out) err_out->append("URL cannot contain spaces");
        return false;
      }
    }
  }
  if (out) {
    out->clear();
    out->append(s);
  }
  return true;
}

inline bool media_url_unreserved(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
         c == '_' || c == '~';
}

// Encodes an absolute local path as a valid RFC 8089 file:// URL for platform::open_url.
// Rejects UNC / network-share paths.
inline bool media_path_to_file_url(Str path, String* out) {
  if (!out) return false;
  out->clear();
  if (media_is_unc_or_decoded(path)) return false;
  String norm;
  if (!media_normalize_path(path, '/', &norm)) return false;
  const Str p = norm.str();
  if (!media_is_absolute_path(p) || media_is_unc(p)) return false;

  static constexpr char kHex[] = "0123456789ABCDEF";
  usize i = 0;
  if (media_is_windows_drive(p)) {
    out->append("file:///");
    out->append(p[0]);
    out->append(':');
    i = 2;
  } else {
    out->append("file://");
    i = 0;
  }
  for (; i < p.len(); ++i) {
    const unsigned char c = (unsigned char)p[i];
    if (c == '/' || media_url_unreserved(c)) {
      out->append((char)c);
    } else {
      out->append('%');
      out->append(kHex[c >> 4]);
      out->append(kHex[c & 0x0F]);
    }
  }
  return true;
}

}  // namespace editor_app

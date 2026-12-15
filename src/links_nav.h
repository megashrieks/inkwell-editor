#pragma once
// Strict external URL validation and page-link target resolution with path-traversal guards.
#include "base/base.h"
#include "page_link.h"
#include "platform/fs.h"

#if IW_OS_WINDOWS
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace editor_app {

inline bool ascii_ieq(Str a, Str b) {
  if (a.len() != b.len()) return false;
  for (usize i = 0; i < a.len(); ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = char(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = char(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

inline bool ascii_istarts_with(Str s, Str prefix) {
  return s.len() >= prefix.len() && ascii_ieq(sub(s, 0, prefix.len()), prefix);
}

inline bool is_ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }
inline bool is_ascii_hex(char c) {
  return is_ascii_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool valid_domain_host(Str host) {
  if (!host.len() || host.len() > 253) return false;
  if (host[0] == '.' || host[0] == '-' || host[host.len() - 1] == '.' || host[host.len() - 1] == '-') return false;
  char prev = 0;
  for (usize i = 0; i < host.len(); ++i) {
    const char c = host[i];
    if (!(is_ascii_alpha(c) || is_ascii_digit(c) || c == '-' || c == '.')) return false;
    if (c == '.' && prev == '.') return false;
    prev = c;
  }
  return true;
}

inline bool valid_http_authority(Str auth) {
  if (!auth.len()) return false;
  for (usize i = 0; i < auth.len(); ++i) {
    if (auth[i] == '@') return false;
  }
  Str host = auth;
  Str port;
  if (auth[0] == '[') {
    usize close = 1;
    while (close < auth.len() && auth[close] != ']') {
      const char c = auth[close];
      if (!is_ascii_hex(c) && c != ':' && c != '.') return false;
      ++close;
    }
    if (close >= auth.len() || close <= 2) return false;
    if (close + 1 < auth.len()) {
      if (auth[close + 1] != ':') return false;
      port = sub(auth, close + 2);
      if (!port.len()) return false;
    }
    host = sub(auth, 0, close + 1);
  } else {
    usize colon = auth.len();
    for (usize i = 0; i < auth.len(); ++i) {
      if (auth[i] == ':') {
        if (colon != auth.len()) return false;
        colon = i;
      }
    }
    if (colon < auth.len()) {
      host = sub(auth, 0, colon);
      port = sub(auth, colon + 1);
      if (!port.len()) return false;
    }
    if (!valid_domain_host(host)) return false;
  }
  if (port.len()) {
    if (port.len() > 5) return false;
    u32 n = 0;
    for (usize i = 0; i < port.len(); ++i) {
      if (!is_ascii_digit(port[i])) return false;
      n = n * 10u + (u32)(port[i] - '0');
    }
    if (n == 0 || n > 65535u) return false;
  }
  return host.len() != 0;
}

inline bool valid_mailto_address(Str addr) {
  if (!addr.len() || addr[0] == '-' || addr[0] == '/') return false;
  usize at = addr.len();
  for (usize i = 0; i < addr.len(); ++i) {
    if (addr[i] == '@') {
      if (at != addr.len()) return false;
      at = i;
    }
  }
  if (at == 0 || at + 1 >= addr.len()) return false;
  const Str local = sub(addr, 0, at);
  const Str domain = sub(addr, at + 1);
  if (local[0] == '.' || local[local.len() - 1] == '.') return false;
  char prev = 0;
  for (usize i = 0; i < local.len(); ++i) {
    const char c = local[i];
    const bool ok = is_ascii_alpha(c) || is_ascii_digit(c) || c == '.' || c == '!' || c == '#' || c == '$' ||
                    c == '%' || c == '&' || c == '*' || c == '+' || c == '/' || c == '=' || c == '?' || c == '_' ||
                    c == '~' || c == '-';
    if (!ok || (c == '.' && prev == '.')) return false;
    prev = c;
  }
  bool has_dot = false;
  for (usize i = 0; i < domain.len(); ++i)
    if (domain[i] == '.') has_dot = true;
  return has_dot && valid_domain_host(domain);
}

// Validates external URLs before opening them with the OS handler.
// Strictly allows only http://, https://, and mailto: and rejects control characters,
// whitespace, and shell/command-injection characters across all platforms.
inline bool validate_external_url(Str raw, String* normalized_out = nullptr) {
  if (!raw.len() || raw.len() > 4096) return false;
  for (usize i = 0; i < raw.len(); ++i) {
    const unsigned char c = (unsigned char)raw[i];
    if (c <= 0x20 || c == 0x7F) return false;
    if (c == '"' || c == '\'' || c == '`' || c == '<' || c == '>' || c == '\\' || c == '{' || c == '}' || c == '|' ||
        c == '^' || c == ';')
      return false;
  }
  Str canonical_scheme;
  usize rest_off = 0;
  if (ascii_istarts_with(raw, "https://")) {
    canonical_scheme = "https://";
    rest_off = 8;
  } else if (ascii_istarts_with(raw, "http://")) {
    canonical_scheme = "http://";
    rest_off = 7;
  } else if (ascii_istarts_with(raw, "mailto:")) {
    canonical_scheme = "mailto:";
    rest_off = 7;
  } else {
    return false;
  }
  const Str rest = sub(raw, rest_off);
  if (!rest.len()) return false;
  if (canonical_scheme == "mailto:") {
    usize q = rest.len();
    for (usize i = 0; i < rest.len(); ++i) {
      if (rest[i] == '?') {
        q = i;
        break;
      }
    }
    if (!valid_mailto_address(sub(rest, 0, q))) return false;
  } else {
    usize end = rest.len();
    for (usize i = 0; i < rest.len(); ++i) {
      if (rest[i] == '/' || rest[i] == '?' || rest[i] == '#') {
        end = i;
        break;
      }
    }
    if (!valid_http_authority(sub(rest, 0, end))) return false;
  }
  if (normalized_out) {
    normalized_out->clear();
    normalized_out->append(canonical_scheme);
    normalized_out->append(rest);
  }
  return true;
}

inline bool is_reserved_device_stem(Str stem) {
  if (ascii_ieq(stem, "con") || ascii_ieq(stem, "prn") || ascii_ieq(stem, "aux") || ascii_ieq(stem, "nul"))
    return true;
  if (stem.len() == 4 && (ascii_istarts_with(stem, "com") || ascii_istarts_with(stem, "lpt")) && stem[3] >= '1' &&
      stem[3] <= '9')
    return true;
  return false;
}

// Validates a [[Title]] page-link title so it maps strictly to a single filename in the current
// document's folder without path traversal, separators, drive prefixes, or reserved device names.
inline bool sanitize_page_link_title(Str title) {
  if (!title.len() || title.len() > 200) return false;
  if (!page_title_ok(title)) return false;
  if (title[0] == ' ' || title[0] == '.' || title[title.len() - 1] == ' ' || title[title.len() - 1] == '.')
    return false;
  for (usize i = 0; i < title.len(); ++i) {
    const unsigned char c = (unsigned char)title[i];
    if (c < 0x20 || c == 0x7F) return false;
    if (c == '/' || c == '\\' || c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
      return false;
    if (c == '.' && i + 1 < title.len() && title[i + 1] == '.') return false;
  }
  usize dot = title.len();
  for (usize i = 0; i < title.len(); ++i) {
    if (title[i] == '.') {
      dot = i;
      break;
    }
  }
  if (is_reserved_device_stem(sub(title, 0, dot))) return false;
  String filename;
  filename.append(title);
  filename.append(".md");
  return fs::valid_name(filename.str());
}

inline bool file_exists_regular(Str path) {
  if (!path.len()) return false;
#if IW_OS_WINDOWS
  const int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.ptr, (int)path.len(), nullptr, 0);
  if (need <= 0) return false;
  Array<wchar_t> w;
  w.resize((u32)need + 1);
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.ptr, (int)path.len(), w.data, need) != need)
    return false;
  w[(u32)need] = 0;
  const DWORD attr = GetFileAttributesW(w.data);
  return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
#else
  String z;
  z.append(path);
  struct stat st;
  return stat(z.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

enum class PageLinkStatus : u8 { Exists, Missing, Unsaved, InvalidTitle };

// Resolves a [[Title]] page link against the folder of current_doc_path.
// Guarantees the returned target path stays strictly inside current_doc_path's folder.
inline PageLinkStatus resolve_page_link_target(Str current_doc_path, Str title, String* path_out = nullptr) {
  if (path_out) path_out->clear();
  if (!sanitize_page_link_title(title)) return PageLinkStatus::InvalidTitle;
  if (!current_doc_path.len()) return PageLinkStatus::Unsaved;
  const Str folder = fs::path_parent(current_doc_path);
  if (!folder.len()) return PageLinkStatus::Unsaved;

  ArenaScope scope(scratch());
  auto build_checked = [&](Str ext, String* out) -> bool {
    String name;
    name.append(title);
    name.append(ext);
    if (!fs::valid_name(name.str())) return false;
    const Str joined = fs::path_join(scratch(), folder, name.str());
    if (!joined.len() || !(fs::path_parent(joined) == folder) || !(fs::path_name(joined) == name.str())) return false;
    out->clear();
    out->append(joined);
    return true;
  };

  String md_path;
  if (!build_checked(".md", &md_path)) return PageLinkStatus::InvalidTitle;
  if (file_exists_regular(md_path.str())) {
    if (path_out) *path_out = move(md_path);
    return PageLinkStatus::Exists;
  }
  String markdown_path;
  if (build_checked(".markdown", &markdown_path) && file_exists_regular(markdown_path.str())) {
    if (path_out) *path_out = move(markdown_path);
    return PageLinkStatus::Exists;
  }
  if (path_out) *path_out = move(md_path);
  return PageLinkStatus::Missing;
}

}  // namespace editor_app

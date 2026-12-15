#pragma once
// Incremental per-line syntax highlighting for code blocks.
// Uses Inkwell's built-in incremental lexers for C/C++, JS/TS/JSX/TSX, Python, Rust, Go, JSON,
// Shell/Bash, Markdown, HTML/XML, CSS, and Diff, and adds stateful per-line lexers for SQL, YAML,
// and TOML with end-state caching so edits only re-tokenize edited lines and downstream lines
// until tokenizer state converges.
#include "editor/editor_highlight.h"

namespace editor_app {

using namespace iw;

enum class ExtraCodeLang : u8 { None, Sql, Yaml, Toml };

struct CodeLang {
  syntax::Lang base = syntax::Lang::Plain;
  ExtraCodeLang extra = ExtraCodeLang::None;

  bool is_plain() const { return base == syntax::Lang::Plain && extra == ExtraCodeLang::None; }
  bool operator==(const CodeLang& o) const { return base == o.base && extra == o.extra; }
  bool operator!=(const CodeLang& o) const { return !(*this == o); }
};

inline CodeLang code_lang_resolve(Str raw) {
  usize a = 0, b = raw.len();
  while (a < b && (raw[a] == ' ' || raw[a] == '\t' || raw[a] == '\r' || raw[a] == '\n')) ++a;
  while (b > a && (raw[b - 1] == ' ' || raw[b - 1] == '\t' || raw[b - 1] == '\r' || raw[b - 1] == '\n')) --b;
  if (a < b && raw[a] == '.') ++a;
  const usize n = b - a;
  if (n > 0 && n <= 16) {
    char low[16];
    for (usize i = 0; i < n; ++i) {
      const char ch = raw[a + i];
      low[i] = ch >= 'A' && ch <= 'Z' ? (char)(ch + 32) : ch;
    }
    const Str l(low, n);
    if (l == Str("sql") || l == Str("sqlite") || l == Str("postgres") || l == Str("postgresql") ||
        l == Str("pgsql") || l == Str("mysql") || l == Str("tsql") || l == Str("plsql"))
      return {syntax::Lang::Plain, ExtraCodeLang::Sql};
    if (l == Str("yaml") || l == Str("yml")) return {syntax::Lang::Plain, ExtraCodeLang::Yaml};
    if (l == Str("toml")) return {syntax::Lang::Plain, ExtraCodeLang::Toml};
  }
  return {syntax::lang_from_name(raw), ExtraCodeLang::None};
}

// Optional process-wide stats hook used by tests to inspect incremental re-tokenization counts.
inline editor::CodeHighlightStats*& code_highlight_stats_hook() {
  static editor::CodeHighlightStats* s = nullptr;
  return s;
}

namespace code_hl_detail {

inline bool is_alpha(char c) { return (u8)((c | 0x20) - 'a') < 26; }
inline bool is_digit(char c) { return (u8)(c - '0') < 10; }
inline bool is_hex(char c) { return is_digit(c) || (u8)((c | 0x20) - 'a') < 6; }
inline bool is_space(char c) { return c == ' ' || c == '\t'; }
inline bool is_ident_start(char c) { return is_alpha(c) || c == '_'; }
inline bool is_ident(char c) { return is_alpha(c) || is_digit(c) || c == '_'; }

inline void push_span(Array<syntax::Span>* out, u32 from, u32 to, syntax::Tok tok) {
  if (!out || from >= to) return;
  IW_ASSERT(out->empty() || out->last().to <= from);
  out->push({from, to, tok});
}

inline bool ieq_upper(Str s, const char* upper) {
  for (usize i = 0; i < s.len(); ++i) {
    if (!upper[i]) return false;
    char ch = s[i];
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    if (ch != upper[i]) return false;
  }
  return upper[s.len()] == '\0';
}

inline bool in_upper_list(Str word, const char* const* list, usize count) {
  for (usize i = 0; i < count; ++i)
    if (ieq_upper(word, list[i])) return true;
  return false;
}

// ---------------------------------------------------------------------------------------------
// SQL per-line stateful lexer
// States: 0 = normal, 1 = block comment /* ... */, 2 = '...' string, 3 = "..." identifier/string

inline syntax::Tok sql_word_tok(Str w) {
  static constexpr const char* kKeywords[] = {
      "ADD",        "ALL",         "ALTER",      "ANALYZE",    "AND",         "AS",          "ASC",
      "BEGIN",      "BETWEEN",     "BY",         "CASCADE",    "CASE",        "CAST",        "CHECK",
      "COLUMN",     "COMMIT",      "CONFLICT",   "CONSTRAINT", "CREATE",      "CROSS",       "DATABASE",
      "DEFAULT",    "DELETE",      "DESC",       "DISTINCT",   "DO",          "DROP",        "ELSE",
      "END",        "EXCEPT",      "EXISTS",     "EXPLAIN",    "FETCH",       "FIRST",       "FOREIGN",
      "FROM",       "FULL",        "GROUP",      "HAVING",     "IF",          "ILIKE",       "IN",
      "INDEX",      "INNER",       "INSERT",     "INTERSECT",  "INTO",        "IS",          "JOIN",
      "KEY",        "LAST",        "LEFT",       "LIKE",       "LIMIT",       "NOT",         "NOTHING",
      "NULLS",      "OFFSET",      "ON",         "OR",         "ORDER",       "OUTER",       "OVER",
      "PARTITION",  "PRAGMA",      "PRIMARY",    "RECURSIVE",  "REFERENCES",  "RENAME",      "REPLACE",
      "RESTRICT",   "RETURNING",   "RIGHT",      "ROLLBACK",   "SCHEMA",      "SELECT",      "SET",
      "TABLE",      "TEMP",        "TEMPORARY",  "THEN",       "TO",          "TRANSACTION", "TRIGGER",
      "UNION",      "UNIQUE",      "UPDATE",     "USING",      "VACUUM",      "VALUES",      "VIEW",
      "WHEN",       "WHERE",       "WINDOW",     "WITH",
  };
  static constexpr const char* kTypes[] = {
      "BIGINT",   "BIGSERIAL", "BINARY",   "BLOB",      "BOOL",      "BOOLEAN",  "BYTEA",    "CHAR",
      "CLOB",     "DATE",      "DATETIME", "DECIMAL",   "DOUBLE",    "FLOAT",    "INT",      "INTEGER",
      "INTERVAL", "JSON",      "JSONB",    "NUMERIC",   "NVARCHAR",  "REAL",     "SERIAL",   "SMALLINT",
      "TEXT",     "TIME",      "TIMESTAMP","TINYINT",   "UUID",      "VARBINARY","VARCHAR",
  };
  static constexpr const char* kConstants[] = {
      "CURRENT_DATE", "CURRENT_TIME", "CURRENT_TIMESTAMP", "FALSE", "NULL", "TRUE",
  };
  if (in_upper_list(w, kKeywords, IW_COUNT(kKeywords))) return syntax::Tok::Keyword;
  if (in_upper_list(w, kTypes, IW_COUNT(kTypes))) return syntax::Tok::Type;
  if (in_upper_list(w, kConstants, IW_COUNT(kConstants))) return syntax::Tok::Constant;
  return syntax::Tok::Text;
}

inline u64 lex_sql_line(u64 state, Str line, Array<syntax::Span>* out) {
  const u32 n = (u32)line.len();
  u32 i = 0;

  if (state == 1) {
    while (i + 1 < n && !(line[i] == '*' && line[i + 1] == '/')) ++i;
    if (i + 1 < n) {
      i += 2;
      push_span(out, 0, i, syntax::Tok::Comment);
      state = 0;
    } else {
      push_span(out, 0, n, syntax::Tok::Comment);
      return 1;
    }
  } else if (state == 2 || state == 3) {
    const char q = state == 2 ? '\'' : '"';
    while (i < n) {
      if (line[i] == q) {
        if (i + 1 < n && line[i + 1] == q) {
          i += 2;
          continue;
        }
        ++i;
        push_span(out, 0, i, syntax::Tok::String);
        state = 0;
        break;
      }
      ++i;
    }
    if (state != 0) {
      push_span(out, 0, n, syntax::Tok::String);
      return state;
    }
  }

  while (i < n) {
    const char c = line[i];
    if (is_space(c)) {
      ++i;
      continue;
    }
    if (c == '-' && i + 1 < n && line[i + 1] == '-') {
      push_span(out, i, n, syntax::Tok::Comment);
      return 0;
    }
    if (c == '/' && i + 1 < n && line[i + 1] == '*') {
      const u32 start = i;
      i += 2;
      while (i + 1 < n && !(line[i] == '*' && line[i + 1] == '/')) ++i;
      if (i + 1 < n) {
        i += 2;
        push_span(out, start, i, syntax::Tok::Comment);
        continue;
      }
      push_span(out, start, n, syntax::Tok::Comment);
      return 1;
    }
    if (c == '\'' || c == '"') {
      const u32 start = i++;
      bool closed = false;
      while (i < n) {
        if (line[i] == c) {
          if (i + 1 < n && line[i + 1] == c) {
            i += 2;
            continue;
          }
          ++i;
          closed = true;
          break;
        }
        ++i;
      }
      push_span(out, start, i, syntax::Tok::String);
      if (!closed) return c == '\'' ? 2u : 3u;
      continue;
    }
    if (c == '`') {
      const u32 start = i++;
      while (i < n && line[i] != '`') ++i;
      if (i < n) ++i;
      push_span(out, start, i, syntax::Tok::Property);
      continue;
    }
    if ((c == '$' || c == '@' || c == ':') && i + 1 < n && (is_ident(line[i + 1]) || is_digit(line[i + 1]))) {
      if (c == ':' && i > 0 && line[i - 1] == ':') {
        ++i;
        continue;
      }
      const u32 start = i++;
      while (i < n && is_ident(line[i])) ++i;
      push_span(out, start, i, syntax::Tok::Variable);
      continue;
    }
    if (c == ':' && i + 1 < n && line[i + 1] == ':') {
      i += 2;
      continue;
    }
    if (is_digit(c)) {
      const u32 start = i++;
      if (c == '0' && i < n && (line[i] == 'x' || line[i] == 'X')) {
        ++i;
        while (i < n && is_hex(line[i])) ++i;
      } else {
        while (i < n && is_digit(line[i])) ++i;
        if (i + 1 < n && line[i] == '.' && is_digit(line[i + 1])) {
          ++i;
          while (i < n && is_digit(line[i])) ++i;
        }
        if (i < n && (line[i] == 'e' || line[i] == 'E')) {
          u32 k = i + 1;
          if (k < n && (line[k] == '+' || line[k] == '-')) ++k;
          if (k < n && is_digit(line[k])) {
            i = k;
            while (i < n && is_digit(line[i])) ++i;
          }
        }
      }
      push_span(out, start, i, syntax::Tok::Constant);
      continue;
    }
    if (is_ident_start(c)) {
      const u32 start = i++;
      while (i < n && (is_ident(line[i]) || line[i] == '$')) ++i;
      const Str word(line.ptr + start, i - start);
      syntax::Tok tok = sql_word_tok(word);
      if (tok == syntax::Tok::Text) {
        u32 k = i;
        while (k < n && is_space(line[k])) ++k;
        if (k < n && line[k] == '(') tok = syntax::Tok::Entity;
      }
      if (tok != syntax::Tok::Text) push_span(out, start, i, tok);
      continue;
    }
    ++i;
  }
  return 0;
}

// ---------------------------------------------------------------------------------------------
// YAML per-line stateful lexer
// States:
//   0                       = normal
//   (1ULL << 16) | min_ind  = multiline block scalar (| or >), requires indent >= min_ind
//   2                       = multiline double-quoted string "..."
//   3                       = multiline single-quoted string '...'

inline bool is_yaml_const_or_num(Str s) {
  if (s.empty()) return false;
  if (s == Str("true") || s == Str("false") || s == Str("null") || s == Str("~") || s == Str("True") ||
      s == Str("False") || s == Str("Null") || s == Str("TRUE") || s == Str("FALSE") || s == Str("NULL") ||
      s == Str("yes") || s == Str("no") || s == Str("Yes") || s == Str("No") || s == Str("YES") || s == Str("NO") ||
      s == Str(".inf") || s == Str("-.inf") || s == Str("+.inf") || s == Str(".nan") || s == Str(".NaN"))
    return true;
  usize p = 0;
  if (s[0] == '-' || s[0] == '+') ++p;
  if (p >= s.len() || !is_digit(s[p])) return false;
  if (s[p] == '0' && p + 2 <= s.len() && (s[p + 1] == 'x' || s[p + 1] == 'X' || s[p + 1] == 'o' || s[p + 1] == 'O')) {
    p += 2;
    if (p == s.len()) return false;
    while (p < s.len()) {
      if (!is_hex(s[p]) && s[p] != '_') return false;
      ++p;
    }
    return true;
  }
  // ISO date YYYY-MM-DD (optional time) or decimal/float number.
  if (s.len() >= p + 10 && is_digit(s[p]) && is_digit(s[p + 1]) && is_digit(s[p + 2]) && is_digit(s[p + 3]) &&
      s[p + 4] == '-' && is_digit(s[p + 5]) && is_digit(s[p + 6]) && s[p + 7] == '-' && is_digit(s[p + 8]) &&
      is_digit(s[p + 9]))
    return true;
  bool seen_dot = false, seen_exp = false;
  while (p < s.len()) {
    const char ch = s[p];
    if (is_digit(ch) || ch == '_') {
      ++p;
    } else if (ch == '.' && !seen_dot && !seen_exp) {
      seen_dot = true;
      ++p;
    } else if ((ch == 'e' || ch == 'E') && !seen_exp && p + 1 < s.len()) {
      seen_exp = true;
      ++p;
      if (p < s.len() && (s[p] == '+' || s[p] == '-')) ++p;
      if (p >= s.len() || !is_digit(s[p])) return false;
    } else {
      return false;
    }
  }
  return true;
}

// Block scalar state packs bit 32 as the active flag and bits 0..31 as min_indent (indent + 1).
constexpr u64 kYamlBlockFlag = 1ULL << 32;
constexpr u64 kYamlIndentMask = 0xFFFFFFFFULL;

inline u64 lex_yaml_values(Str line, u32 i, u32 indent, bool allow_block_scalar, Array<syntax::Span>* out) {
  const u32 n = (u32)line.len();
  while (i < n && is_space(line[i])) ++i;
  if (i >= n) return 0;

  if (allow_block_scalar && (line[i] == '|' || line[i] == '>')) {
    u32 k = i + 1;
    while (k < n && (line[k] == '-' || line[k] == '+' || (line[k] >= '1' && line[k] <= '9'))) ++k;
    u32 sp = k;
    while (sp < n && is_space(line[sp])) ++sp;
    if (sp == n || line[sp] == '#') {
      push_span(out, i, k, syntax::Tok::Keyword);
      if (sp < n && line[sp] == '#') push_span(out, sp, n, syntax::Tok::Comment);
      const u32 min_indent = indent < 0xFFFFFFFFu ? indent + 1u : 0xFFFFFFFFu;
      return kYamlBlockFlag | (u64)min_indent;
    }
  }

  while (i < n) {
    if (is_space(line[i])) {
      ++i;
      continue;
    }
    const char c = line[i];
    if (c == '#' && (i == 0 || is_space(line[i - 1]))) {
      push_span(out, i, n, syntax::Tok::Comment);
      return 0;
    }
    if (c == '"') {
      const u32 start = i++;
      bool closed = false;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i] == '"') {
          ++i;
          closed = true;
          break;
        }
        ++i;
      }
      push_span(out, start, i, syntax::Tok::String);
      if (!closed) return 2;
      continue;
    }
    if (c == '\'') {
      const u32 start = i++;
      bool closed = false;
      while (i < n) {
        if (line[i] == '\'') {
          if (i + 1 < n && line[i + 1] == '\'') {
            i += 2;
            continue;
          }
          ++i;
          closed = true;
          break;
        }
        ++i;
      }
      push_span(out, start, i, syntax::Tok::String);
      if (!closed) return 3;
      continue;
    }
    if (c == '&' || c == '*') {
      const u32 start = i++;
      while (i < n && !is_space(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}' && line[i] != ':') ++i;
      push_span(out, start, i, syntax::Tok::Variable);
      continue;
    }
    if (c == '!') {
      const u32 start = i++;
      while (i < n && !is_space(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}') ++i;
      push_span(out, start, i, syntax::Tok::Type);
      continue;
    }
    if (c == '[' || c == ']' || c == '{' || c == '}' || c == ',' || c == ':') {
      ++i;
      continue;
    }
    // Check inline flow mapping key (`k: v`) inside `{ ... }`.
    const u32 start = i;
    while (i < n && !is_space(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}' && line[i] != ':') ++i;
    if (i < n && line[i] == ':' && (i + 1 == n || is_space(line[i + 1]) || line[i + 1] == ',' || line[i + 1] == '}')) {
      push_span(out, start, i, syntax::Tok::Property);
      ++i;
      continue;
    }
    // Plain word/scalar token.
    const Str tok(line.ptr + start, i - start);
    if (is_yaml_const_or_num(tok)) {
      // Only treat as standalone constant/number when followed by delimiter or EOL.
      u32 k = i;
      while (k < n && is_space(line[k])) ++k;
      if (k == n || line[k] == '#' || line[k] == ',' || line[k] == ']' || line[k] == '}')
        push_span(out, start, i, syntax::Tok::Constant);
    }
  }
  return 0;
}

inline u64 lex_yaml_line(u64 state, Str line, Array<syntax::Span>* out) {
  const u32 n = (u32)line.len();
  u32 indent = 0;
  while (indent < n && line[indent] == ' ') ++indent;

  if (state & kYamlBlockFlag) {
    const u32 min_indent = (u32)(state & kYamlIndentMask);
    u32 non_ws = indent;
    while (non_ws < n && is_space(line[non_ws])) ++non_ws;
    if (non_ws == n) return state;  // blank line stays inside block scalar
    if (indent >= min_indent) {
      push_span(out, indent, n, syntax::Tok::String);
      return state;
    }
    state = 0;  // dedented out of block scalar
  }

  u32 i = 0;
  if (state == 2) {
    bool closed = false;
    while (i < n) {
      if (line[i] == '\\' && i + 1 < n) {
        i += 2;
        continue;
      }
      if (line[i] == '"') {
        ++i;
        closed = true;
        break;
      }
      ++i;
    }
    push_span(out, 0, i, syntax::Tok::String);
    if (!closed) return 2;
    return lex_yaml_values(line, i, indent, false, out);
  }
  if (state == 3) {
    bool closed = false;
    while (i < n) {
      if (line[i] == '\'') {
        if (i + 1 < n && line[i + 1] == '\'') {
          i += 2;
          continue;
        }
        ++i;
        closed = true;
        break;
      }
      ++i;
    }
    push_span(out, 0, i, syntax::Tok::String);
    if (!closed) return 3;
    return lex_yaml_values(line, i, indent, false, out);
  }

  i = indent;
  while (i < n && is_space(line[i])) ++i;
  if (i >= n) return 0;

  // Document start/end markers at column 0.
  if (i == 0 && n >= 3 &&
      ((line[0] == '-' && line[1] == '-' && line[2] == '-') ||
       (line[0] == '.' && line[1] == '.' && line[2] == '.')) &&
      (n == 3 || is_space(line[3]))) {
    push_span(out, 0, 3, syntax::Tok::Heading);
    return lex_yaml_values(line, 3, 0, false, out);
  }

  if (line[i] == '#') {
    push_span(out, i, n, syntax::Tok::Comment);
    return 0;
  }

  // Optional sequence entry dashes (`- item`, `- key: val`).
  bool after_dash = false;
  while (i < n && line[i] == '-' && (i + 1 == n || is_space(line[i + 1]))) {
    after_dash = true;
    ++i;
    while (i < n && is_space(line[i])) ++i;
  }
  if (i >= n) return 0;
  if (line[i] == '#') {
    push_span(out, i, n, syntax::Tok::Comment);
    return 0;
  }

  // Quoted mapping key (`"key": val` or `'key': val`).
  if (line[i] == '"' || line[i] == '\'') {
    const char q = line[i];
    u32 k = i + 1;
    while (k < n) {
      if (q == '"' && line[k] == '\\' && k + 1 < n) {
        k += 2;
        continue;
      }
      if (line[k] == q) {
        if (q == '\'' && k + 1 < n && line[k + 1] == '\'') {
          k += 2;
          continue;
        }
        ++k;
        break;
      }
      ++k;
    }
    u32 sp = k;
    while (sp < n && is_space(line[sp])) ++sp;
    if (k <= n && sp < n && line[sp] == ':' && (sp + 1 == n || is_space(line[sp + 1]))) {
      push_span(out, i, k, syntax::Tok::Property);
      return lex_yaml_values(line, sp + 1, indent, true, out);
    }
    return lex_yaml_values(line, i, indent, after_dash, out);
  }

  // Unquoted mapping key (`key: value`).
  if (line[i] != '[' && line[i] != '{' && line[i] != '|' && line[i] != '>' && line[i] != '&' && line[i] != '*' &&
      line[i] != '!') {
    u32 colon = n;
    for (u32 k = i; k < n; ++k) {
      if (line[k] == '#' && k > i && is_space(line[k - 1])) break;
      if (line[k] == ':' && (k + 1 == n || is_space(line[k + 1]))) {
        colon = k;
        break;
      }
    }
    if (colon < n && colon > i) {
      u32 key_end = colon;
      while (key_end > i && is_space(line[key_end - 1])) --key_end;
      push_span(out, i, key_end, syntax::Tok::Property);
      return lex_yaml_values(line, colon + 1, indent, true, out);
    }
  }

  return lex_yaml_values(line, i, indent, after_dash, out);
}

// ---------------------------------------------------------------------------------------------
// TOML per-line stateful lexer
// States: 0 = normal, 1 = multiline basic """...""", 2 = multiline literal '''...'''

inline bool is_toml_bare_key_char(char c) { return is_alpha(c) || is_digit(c) || c == '_' || c == '-'; }

inline bool is_toml_const_or_num(Str s) {
  if (s.empty()) return false;
  if (s == Str("true") || s == Str("false") || s == Str("inf") || s == Str("+inf") || s == Str("-inf") ||
      s == Str("nan") || s == Str("+nan") || s == Str("-nan"))
    return true;
  usize p = 0;
  if (s[0] == '+' || s[0] == '-') ++p;
  if (p >= s.len() || !is_digit(s[p])) return false;
  if (s[p] == '0' && p + 2 <= s.len() && (s[p + 1] == 'x' || s[p + 1] == 'o' || s[p + 1] == 'b')) {
    p += 2;
    if (p == s.len()) return false;
    while (p < s.len()) {
      if (!is_hex(s[p]) && s[p] != '_') return false;
      ++p;
    }
    return true;
  }
  // Date / time / datetime (YYYY-MM-DD... or HH:MM:SS...) or number.
  for (usize k = p; k < s.len(); ++k) {
    const char ch = s[k];
    if (!(is_digit(ch) || ch == '_' || ch == '.' || ch == '-' || ch == '+' || ch == ':' || ch == 'T' || ch == 't' ||
          ch == 'Z' || ch == 'z' || ch == 'e' || ch == 'E'))
      return false;
  }
  return true;
}

inline u64 lex_toml_values(Str line, u32 i, Array<syntax::Span>* out) {
  const u32 n = (u32)line.len();
  while (i < n) {
    if (is_space(line[i])) {
      ++i;
      continue;
    }
    const char c = line[i];
    if (c == '#') {
      push_span(out, i, n, syntax::Tok::Comment);
      return 0;
    }
    if (c == '"' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '"') {
      const u32 start = i;
      i += 3;
      bool closed = false;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i] == '"' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '"') {
          i += 3;
          u32 extra = 0;
          while (i < n && line[i] == '"' && extra < 2) {
            ++i;
            ++extra;
          }
          closed = true;
          break;
        }
        ++i;
      }
      push_span(out, start, i, syntax::Tok::String);
      if (!closed) return 1;
      continue;
    }
    if (c == '\'' && i + 2 < n && line[i + 1] == '\'' && line[i + 2] == '\'') {
      const u32 start = i;
      i += 3;
      bool closed = false;
      while (i < n) {
        if (line[i] == '\'' && i + 2 < n && line[i + 1] == '\'' && line[i + 2] == '\'') {
          i += 3;
          u32 extra = 0;
          while (i < n && line[i] == '\'' && extra < 2) {
            ++i;
            ++extra;
          }
          closed = true;
          break;
        }
        ++i;
      }
      push_span(out, start, i, syntax::Tok::String);
      if (!closed) return 2;
      continue;
    }
    if (c == '"') {
      const u32 start = i++;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i] == '"') {
          ++i;
          break;
        }
        ++i;
      }
      // Inline table quoted key (`"k" = v`).
      u32 k = i;
      while (k < n && is_space(line[k])) ++k;
      const syntax::Tok tok = (k < n && (line[k] == '=' || line[k] == '.')) ? syntax::Tok::Property : syntax::Tok::String;
      push_span(out, start, i, tok);
      continue;
    }
    if (c == '\'') {
      const u32 start = i++;
      while (i < n && line[i] != '\'') ++i;
      if (i < n) ++i;
      u32 k = i;
      while (k < n && is_space(line[k])) ++k;
      const syntax::Tok tok = (k < n && (line[k] == '=' || line[k] == '.')) ? syntax::Tok::Property : syntax::Tok::String;
      push_span(out, start, i, tok);
      continue;
    }
    if (c == '[' || c == ']' || c == '{' || c == '}' || c == ',' || c == '=' || c == '.') {
      ++i;
      continue;
    }
    const u32 start = i;
    while (i < n && !is_space(line[i]) && line[i] != ',' && line[i] != ']' && line[i] != '}' && line[i] != '=' &&
           line[i] != '#')
      ++i;
    u32 k = i;
    while (k < n && is_space(line[k])) ++k;
    if (k < n && line[k] == '=') {
      push_span(out, start, i, syntax::Tok::Property);
      continue;
    }
    const Str tok(line.ptr + start, i - start);
    if (is_toml_const_or_num(tok)) push_span(out, start, i, syntax::Tok::Constant);
  }
  return 0;
}

inline u64 lex_toml_line(u64 state, Str line, Array<syntax::Span>* out) {
  const u32 n = (u32)line.len();
  u32 i = 0;

  if (state == 1) {
    bool closed = false;
    while (i < n) {
      if (line[i] == '\\' && i + 1 < n) {
        i += 2;
        continue;
      }
      if (line[i] == '"' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '"') {
        i += 3;
        u32 extra = 0;
        while (i < n && line[i] == '"' && extra < 2) {
          ++i;
          ++extra;
        }
        closed = true;
        break;
      }
      ++i;
    }
    push_span(out, 0, i, syntax::Tok::String);
    if (!closed) return 1;
    return lex_toml_values(line, i, out);
  }
  if (state == 2) {
    bool closed = false;
    while (i < n) {
      if (line[i] == '\'' && i + 2 < n && line[i + 1] == '\'' && line[i + 2] == '\'') {
        i += 3;
        u32 extra = 0;
        while (i < n && line[i] == '\'' && extra < 2) {
          ++i;
          ++extra;
        }
        closed = true;
        break;
      }
      ++i;
    }
    push_span(out, 0, i, syntax::Tok::String);
    if (!closed) return 2;
    return lex_toml_values(line, i, out);
  }

  while (i < n && is_space(line[i])) ++i;
  if (i >= n) return 0;
  if (line[i] == '#') {
    push_span(out, i, n, syntax::Tok::Comment);
    return 0;
  }

  // Table header: [table] or [[array.table]].
  if (line[i] == '[') {
    const u32 start = i;
    const bool dbl = i + 1 < n && line[i + 1] == '[';
    i += dbl ? 2u : 1u;
    char q = 0;
    while (i < n) {
      if (q) {
        if (q == '"' && line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i] == q) q = 0;
        ++i;
      } else if (line[i] == '"' || line[i] == '\'') {
        q = line[i++];
      } else if (line[i] == ']') {
        if (dbl && i + 1 < n && line[i + 1] == ']') {
          i += 2;
          break;
        }
        if (!dbl) {
          ++i;
          break;
        }
        ++i;
      } else if (line[i] == '#') {
        break;
      } else {
        ++i;
      }
    }
    push_span(out, start, i, syntax::Tok::Heading);
    return lex_toml_values(line, i, out);
  }

  // Key-value assignment (`a.b."c" = value`). Scan ahead to confirm an unquoted '=' exists.
  u32 eq = n;
  {
    u32 k = i;
    while (k < n) {
      if (is_space(line[k]) || line[k] == '.') {
        ++k;
      } else if (line[k] == '=') {
        eq = k;
        break;
      } else if (line[k] == '"') {
        ++k;
        while (k < n && line[k] != '"') k += (line[k] == '\\' && k + 1 < n) ? 2u : 1u;
        if (k < n) ++k;
      } else if (line[k] == '\'') {
        ++k;
        while (k < n && line[k] != '\'') ++k;
        if (k < n) ++k;
      } else if (is_toml_bare_key_char(line[k])) {
        while (k < n && is_toml_bare_key_char(line[k])) ++k;
      } else {
        break;
      }
    }
  }
  if (eq < n) {
    while (i < eq) {
      if (is_space(line[i]) || line[i] == '.') {
        ++i;
      } else if (line[i] == '"') {
        const u32 s = i++;
        while (i < eq && line[i] != '"') i += (line[i] == '\\' && i + 1 < eq) ? 2u : 1u;
        if (i < eq) ++i;
        push_span(out, s, i, syntax::Tok::Property);
      } else if (line[i] == '\'') {
        const u32 s = i++;
        while (i < eq && line[i] != '\'') ++i;
        if (i < eq) ++i;
        push_span(out, s, i, syntax::Tok::Property);
      } else {
        const u32 s = i;
        while (i < eq && is_toml_bare_key_char(line[i])) ++i;
        push_span(out, s, i, syntax::Tok::Property);
      }
    }
    return lex_toml_values(line, eq + 1, out);
  }

  return lex_toml_values(line, i, out);
}

inline u64 lex_extra_line(ExtraCodeLang extra, u64 state, Str line, Array<syntax::Span>* out) {
  switch (extra) {
    case ExtraCodeLang::Sql: return lex_sql_line(state, line, out);
    case ExtraCodeLang::Yaml: return lex_yaml_line(state, line, out);
    case ExtraCodeLang::Toml: return lex_toml_line(state, line, out);
    case ExtraCodeLang::None: break;
  }
  return 0;
}

// ---------------------------------------------------------------------------------------------
// Incremental per-block cache (supports both Inkwell built-in langs and ExtraCodeLang)

struct CodeHighlightCache {
  CodeLang lang;
  syntax::LineStates states;
  Array<u64> extra_starts;      // start state of each line for ExtraCodeLang
  Array<u32> line_start;        // byte offset where each line starts
  Array<text::ColorRun> runs;   // block runs, ordered by offset
  Array<syntax::Span> spans;    // scratch: one line's spans
  Array<text::ColorRun> fresh;  // scratch: runs of lines re-tokenized by an edit
  String joined[2];             // scratch: concatenated text for multi-child blocks
  u32 len = 0;
  bool filled = false;
};

struct CodeHighlight {
  editor::EditorDecorations hooks;
  editor::CodeHighlightStats* stats = nullptr;
};

inline bool block_text(const model::Node* block, String* scratch, Str* text) {
  const i32 n = block->child_count();
  if (n == 1 && block->child(0)->is_text()) {
    *text = block->child(0)->text();
    return true;
  }
  scratch->clear();
  for (i32 i = 0; i < n; ++i) {
    const model::Node* child = block->child(i);
    if (!child->is_text()) return false;
    scratch->append(child->text());
  }
  *text = scratch->str();
  return true;
}

inline Str line_slice(const CodeHighlightCache* k, Str text, u32 i) {
  const u32 from = k->line_start[i];
  u32 to = i + 1 < k->line_start.len ? k->line_start[i + 1] - 1 : (u32)text.len();
  if (to > from && text.ptr[to - 1] == '\r') --to;
  return Str(text.ptr + from, to - from);
}

inline u32 containing_line(const CodeHighlightCache* k, u32 at) {
  u32 lo = 0, hi = k->line_start.len;
  while (lo + 1 < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (k->line_start[mid] <= at) lo = mid;
    else hi = mid;
  }
  return lo;
}

inline u32 run_at(const CodeHighlightCache* k, u32 lo, u32 at) {
  u32 hi = k->runs.len;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (k->runs[mid].from < at) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

struct BuiltinPass {
  CodeHighlightCache* k;
  Str text;
  Array<text::ColorRun>* out;
  u32 next;
  bool ordered;
};

inline u32 builtin_update(BuiltinPass* p) {
  CodeHighlightCache* k = p->k;
  return syntax::line_states_update(
      &k->states, k->line_start.len, [p](u32 i) { return line_slice(p->k, p->text, i); }, &k->spans,
      [p](u32 i, Slice<const syntax::Span> spans) {
        if (i != p->next) {
          p->ordered = false;
          return;
        }
        syntax::code_runs(line_slice(p->k, p->text, i), spans, p->k->line_start[i], false, p->out);
        ++p->next;
      });
}

inline void builtin_scan(BuiltinPass* p, u32 i) {
  CodeHighlightCache* k = p->k;
  const Str line = line_slice(k, p->text, i);
  k->spans.clear();
  syntax::highlight_line(k->states.lang, k->states.starts[i], line, 0, &k->spans);
  syntax::code_runs(line, k->spans.slice(), k->line_start[i], false, p->out);
}

inline void cold_highlight(CodeHighlightCache* k, CodeLang lang, Str text, editor::CodeHighlightStats* stats) {
  const u32 len = (u32)text.len();
  k->lang = lang;
  k->line_start.clear();
  k->line_start.push(0);
  for (u32 j = 0; j < len; ++j)
    if (text.ptr[j] == '\n') k->line_start.push(j + 1);
  const u32 n = k->line_start.len;
  k->runs.clear();

  u32 tokenized = 0;
  if (lang.extra == ExtraCodeLang::None) {
    k->extra_starts.clear();
    syntax::line_states_reset(&k->states, lang.base, n);
    BuiltinPass p = {k, text, &k->runs, 0, true};
    tokenized = builtin_update(&p);
    IW_ASSERT(p.ordered && p.next == n - 1);
    builtin_scan(&p, n - 1);
  } else {
    k->states.starts.clear();
    k->extra_starts.clear();
    k->extra_starts.resize(n);
    k->extra_starts[0] = 0;
    for (u32 j = 0; j < n; ++j) {
      const Str line = line_slice(k, text, j);
      k->spans.clear();
      const u64 next_st = lex_extra_line(lang.extra, k->extra_starts[j], line, &k->spans);
      syntax::code_runs(line, k->spans.slice(), k->line_start[j], false, &k->runs);
      if (j + 1 < n) k->extra_starts[j + 1] = next_st;
    }
    tokenized = n > 0 ? n - 1 : 0;
  }

  k->len = len;
  k->filled = true;
  if (stats) {
    stats->lines_tokenized += tokenized;
    stats->lines_highlighted += n;
    stats->lines_scanned += n;
    ++stats->blocks_highlighted;
  }
}

inline bool warm_highlight(CodeHighlightCache* k, Str old, Str text, editor::CodeHighlightStats* stats) {
  const u32 ol = (u32)old.len(), nl = (u32)text.len(), common = min(ol, nl);
  u32 pre = 0, suf = 0;
  while (common - pre >= 64 && !memcmp(old.ptr + pre, text.ptr + pre, 64)) pre += 64;
  while (pre < common && old.ptr[pre] == text.ptr[pre]) ++pre;
  if (pre == ol && pre == nl) return true;
  while (common - pre - suf >= 64 && !memcmp(old.ptr + ol - suf - 64, text.ptr + nl - suf - 64, 64)) suf += 64;
  while (suf < common - pre && old.ptr[ol - 1 - suf] == text.ptr[nl - 1 - suf]) ++suf;

  const u32 first = containing_line(k, pre);
  const u32 last = containing_line(k, ol - suf);
  const u32 removed = last - first;
  u32 inserted = 0;
  for (u32 j = pre; j < nl - suf; ++j) inserted += text.ptr[j] == '\n';
  const u32 delta = nl - ol;  // modular offset delta
  const u32 ra = run_at(k, 0, k->line_start[first]);

  Array<u32>& ls = k->line_start;
  if (inserted < removed) ls.remove_range(first + 1 + inserted, last + 1);
  if (inserted > removed) {
    const u32 grow = inserted - removed, len = ls.len;
    ls.resize(len + grow);
    memmove(ls.data + last + 1 + grow, ls.data + last + 1, (usize)(len - last - 1) * sizeof(u32));
  }
  u32 idx = first;
  for (u32 j = pre; j < nl - suf; ++j)
    if (text.ptr[j] == '\n') ls[++idx] = j + 1;
  if (delta)
    for (u32 j = idx + 1; j < ls.len; ++j) ls[j] += delta;
  const u32 n = ls.len;

  u32 hi = 0;
  u32 tokenized = 0;
  u32 scanned = 0;
  k->fresh.clear();

  if (k->lang.extra == ExtraCodeLang::None) {
    syntax::line_states_edit(&k->states, first, removed, inserted);
    if (k->states.starts.len != n) return false;
    const syntax::LineState saved = k->states.starts[n - 1];
    BuiltinPass p = {k, text, &k->fresh, first, true};
    tokenized = builtin_update(&p);
    if (!p.ordered) return false;
    hi = p.next;
    scanned = tokenized;
    if (first + inserted >= n - 1 || k->states.starts[n - 1] != saved) {
      if (hi != n - 1) return false;
      builtin_scan(&p, n - 1);
      hi = n;
      ++scanned;
    }
    if (hi <= first + inserted) return false;
  } else {
    Array<u64>& es = k->extra_starts;
    if (inserted < removed) es.remove_range(first + 1 + inserted, last + 1);
    if (inserted > removed) {
      const u32 grow = inserted - removed, len = es.len;
      es.resize(len + grow);
      memmove(es.data + last + 1 + grow, es.data + last + 1, (usize)(len - last - 1) * sizeof(u64));
      for (u32 j = first + 1; j <= first + inserted; ++j) es[j] = 0;
    }
    if (es.len != n) return false;

    u32 j = first;
    while (j < n) {
      const Str line = line_slice(k, text, j);
      k->spans.clear();
      const u64 next_st = lex_extra_line(k->lang.extra, es[j], line, &k->spans);
      syntax::code_runs(line, k->spans.slice(), ls[j], false, &k->fresh);
      ++scanned;
      ++j;
      if (j == n) break;
      ++tokenized;
      if (j <= first + inserted) {
        es[j] = next_st;
      } else if (es[j] == next_st) {
        break;  // downstream tokenizer state converged
      } else {
        es[j] = next_st;
      }
    }
    hi = j;
    if (hi <= first + inserted) return false;
  }

  Array<text::ColorRun>& runs = k->runs;
  const u32 rb = hi < n ? run_at(k, ra, ls[hi] - delta) : runs.len;
  const u32 f = k->fresh.len, gone = rb - ra;
  if (f < gone) runs.remove_range(ra + f, rb);
  if (f > gone) {
    const u32 grow = f - gone, len = runs.len;
    runs.resize(len + grow);
    memmove(runs.data + rb + grow, runs.data + rb, (usize)(len - rb) * sizeof(text::ColorRun));
  }
  if (f) memcpy(runs.data + ra, k->fresh.data, (usize)f * sizeof(text::ColorRun));
  if (delta)
    for (u32 j = ra + f; j < runs.len; ++j) {
      runs[j].from += delta;
      runs[j].to += delta;
    }
  k->len = nl;
  if (stats) {
    stats->lines_tokenized += tokenized;
    stats->lines_highlighted += hi - first;
    stats->lines_scanned += scanned;
    ++stats->blocks_highlighted;
  }
  return true;
}

inline Slice<const text::ColorRun> code_highlight_runs(const editor::EditorDecorate& d) {
  const CodeHighlight* h = (const CodeHighlight*)d.data;
  editor::CodeHighlightStats* stats = h->stats ? h->stats : code_highlight_stats_hook();
  CodeHighlightCache* k = (CodeHighlightCache*)*d.cache;
  const CodeLang lang = d.block->type->code ? code_lang_resolve(d.block->attr("language").str()) : CodeLang{};
  if (!lang.is_plain() && !k) *d.cache = k = heap_new<CodeHighlightCache>();
  Str text;
  if (lang.is_plain() || !block_text(d.block, &k->joined[0], &text)) {
    if (k) heap_delete(k);
    *d.cache = nullptr;
    return {};
  }
  if (k->filled && k->lang == lang) {
    if (d.before == d.block) return k->runs.slice();
    Str old;
    if (d.before && d.before->type->code && block_text(d.before, &k->joined[1], &old) && (u32)old.len() == k->len &&
        warm_highlight(k, old, text, stats))
      return k->runs.slice();
  }
  cold_highlight(k, lang, text, stats);
  return k->runs.slice();
}

inline void code_highlight_drop(void* cache) { heap_delete((CodeHighlightCache*)cache); }

}  // namespace code_hl_detail

inline model::PluginRef code_highlight_plugin(editor::CodeHighlightStats* stats = nullptr) {
  code_hl_detail::CodeHighlight* h = heap_new<code_hl_detail::CodeHighlight>();
  h->stats = stats;
  h->hooks = {.runs = code_hl_detail::code_highlight_runs, .drop = code_hl_detail::code_highlight_drop, .data = h};
  const model::PluginExtension extensions[] = {{&editor::kEditorDecorationsKey, &h->hooks}};
  return model::plugin_create({.name = "code-highlight",
                               .extensions = {extensions, 1},
                               .data = h,
                               .destroy_data = [](void* data) { heap_delete((code_hl_detail::CodeHighlight*)data); }});
}

}  // namespace editor_app

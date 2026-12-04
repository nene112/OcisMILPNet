#include "lp_parse.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>

namespace ocis_lp_seed {
namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// ---------------------------------------------------------------- text helpers

std::string strip(const std::string& s) {
  std::size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string lower(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return s;
}

bool starts_with(const std::string& s, const char* p) {
  return s.compare(0, std::char_traits<char>::length(p), p) == 0;
}

bool ends_with(const std::string& s, const char* p) {
  const std::size_t n = std::char_traits<char>::length(p);
  return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
}

bool is_num(const std::string& t) {
  if (lower(t).find("inf") != std::string::npos) return true;
  // ^[+-]?\d+\.?\d*(?:[eE][+-]?\d+)?$
  std::size_t i = 0;
  if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
  std::size_t digits = 0;
  while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) { ++i; ++digits; }
  if (digits == 0) return false;
  if (i < t.size() && t[i] == '.') {
    ++i;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) ++i;
  }
  if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
    ++i;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
    std::size_t ed = 0;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) { ++i; ++ed; }
    if (ed == 0) return false;
  }
  return i == t.size();
}

double tonum(const std::string& raw) {
  const std::string t = lower(strip(raw));
  const std::size_t pos = t.find("inf");
  if (pos != std::string::npos) {
    const bool negative = !t.empty() && t[0] == '-';
    return negative ? -kInf : kInf;
  }
  return std::strtod(t.c_str(), nullptr);
}

std::vector<std::string> split_ws(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream in(s);
  std::string tok;
  while (in >> tok) out.push_back(tok);
  return out;
}

// Python's s.split('<=') with each part stripped.
std::vector<std::string> split_le(const std::string& s) {
  std::vector<std::string> parts;
  std::size_t start = 0;
  for (;;) {
    const std::size_t p = s.find("<=", start);
    if (p == std::string::npos) {
      parts.push_back(strip(s.substr(start)));
      break;
    }
    parts.push_back(strip(s.substr(start, p - start)));
    start = p + 2;
  }
  return parts;
}

// ---------------------------------------------------------------- ordered defs

// Mirrors a Python dict: insertion order is the column order, and the default
// bounds depend on where the name was first seen.
class Defs {
 public:
  struct Entry {
    std::string name;
    double lower = 0.0;
    double upper = kInf;
  };

  Entry& ensure_zero_default(const std::string& name) {
    const auto it = index_.find(name);
    if (it != index_.end()) return entries_[it->second];
    index_.emplace(name, entries_.size());
    entries_.push_back(Entry{name, 0.0, kInf});
    return entries_.back();
  }

  Entry& ensure_free_default(const std::string& name) {
    const auto it = index_.find(name);
    if (it != index_.end()) return entries_[it->second];
    index_.emplace(name, entries_.size());
    entries_.push_back(Entry{name, -kInf, kInf});
    return entries_.back();
  }

  void set_both(const std::string& name, double lo, double hi) {
    Entry& e = ensure_free_default(name);
    e.lower = lo;
    e.upper = hi;
  }

  bool has(const std::string& name) const { return index_.find(name) != index_.end(); }
  std::vector<Entry>& entries() { return entries_; }
  const std::vector<Entry>& entries() const { return entries_; }

 private:
  std::vector<Entry> entries_;
  std::unordered_map<std::string, std::size_t> index_;
};

// ---------------------------------------------------------------- term parsing

struct Term {
  std::string name;
  double coef;
};

// Faithful port of lp_lib.terms.
std::vector<Term> terms(const std::string& s) {
  std::vector<Term> out;
  const std::vector<std::string> toks = split_ws(s);
  std::size_t i = 0;
  while (i < toks.size()) {
    const std::string& t = toks[i];
    double coef = 1.0;
    std::string name;
    if (t == "+" || t == "-") {
      if (i + 1 >= toks.size()) break;
      coef = (t == "-") ? -1.0 : 1.0;
      name = toks[i + 1];
      i += 2;
    } else if (is_num(t)) {
      if (i + 1 >= toks.size()) break;
      coef = std::strtod(t.c_str(), nullptr);
      name = toks[i + 1];
      i += 2;
    } else if (t.size() > 1 && (t[0] == '+' || t[0] == '-')) {
      coef = (t[0] == '-') ? -1.0 : 1.0;
      name = t.substr(1);
      i += 1;
    } else {
      coef = 1.0;
      name = t;
      i += 1;
    }
    if (name == "<=" || name == ">=" || name == "=") break;
    out.push_back(Term{name, coef});
  }
  return out;
}

// Faithful port of lp_lib.bound_line.
void bound_line(const std::string& raw, Defs& defs) {
  const std::string s = strip(raw);
  if (s.empty()) return;
  if (ends_with(s, " free")) {
    const std::vector<std::string> toks = split_ws(s);
    if (!toks.empty()) {
      Defs::Entry& e = defs.ensure_free_default(toks[0]);
      e.lower = -kInf;
      e.upper = kInf;
    }
    return;
  }
  const std::vector<std::string> parts = split_le(s);
  if (parts.size() == 2) {
    const std::string& a = parts[0];
    const std::string& b = parts[1];
    if (is_num(a) && !is_num(b)) {
      Defs::Entry& e = defs.ensure_free_default(b);
      e.lower = tonum(a);
      return;
    }
    if (is_num(b) && !is_num(a)) {
      Defs::Entry& e = defs.ensure_free_default(a);
      e.upper = tonum(b);
      return;
    }
    return;
  }
  if (parts.size() == 3) {
    defs.set_both(parts[1], tonum(parts[0]), tonum(parts[2]));
  }
}

// Faithful port of the block scan in lp_lib.parse.
bool block_header(const std::string& stripped, std::string& body) {
  // ^([A-Za-z_][\w\.]*):(.*)$
  if (stripped.empty()) return false;
  const unsigned char c0 = static_cast<unsigned char>(stripped[0]);
  if (!(std::isalpha(c0) || stripped[0] == '_')) return false;
  std::size_t i = 1;
  while (i < stripped.size()) {
    const unsigned char c = static_cast<unsigned char>(stripped[i]);
    if (std::isalnum(c) || c == '_' || c == '.') { ++i; continue; }
    break;
  }
  if (i >= stripped.size() || stripped[i] != ':') return false;
  body = stripped.substr(i + 1);
  return true;
}

}  // namespace

bool parse_lp_file(const std::string& path, LpModel& out, std::string& error) {
  out = LpModel{};
  error.clear();

  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "cannot open " + path;
    return false;
  }
  std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();

  std::vector<std::string> lines;
  {
    std::size_t start = 0;
    while (start <= raw.size()) {
      const std::size_t nl = raw.find('\n', start);
      const std::size_t end = (nl == std::string::npos) ? raw.size() : nl;
      std::string line = raw.substr(start, end - start);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(std::move(line));
      if (nl == std::string::npos) break;
      start = nl + 1;
    }
  }
  if (lines.empty()) {
    error = "empty file " + path;
    return false;
  }

  std::vector<std::string> low(lines.size());
  for (std::size_t i = 0; i < lines.size(); ++i) low[i] = lower(strip(lines[i]));

  std::size_t i_min = std::string::npos, i_sub = std::string::npos;
  std::size_t i_bnd = std::string::npos, i_end = std::string::npos, i_bin = std::string::npos;
  for (std::size_t i = 0; i < low.size(); ++i) {
    if (i_min == std::string::npos && starts_with(low[i], "minimize")) i_min = i;
    if (i_sub == std::string::npos && starts_with(low[i], "subject to")) i_sub = i;
    if (i_bnd == std::string::npos && low[i] == "bounds") i_bnd = i;
    if (i_bin == std::string::npos && low[i] == "binaries") i_bin = i;
    if (i_end == std::string::npos && low[i] == "end") i_end = i;
  }
  if (i_min == std::string::npos || i_sub == std::string::npos ||
      i_bnd == std::string::npos || i_end == std::string::npos) {
    error = "missing section header (Minimize/Subject to/Bounds/End)";
    return false;
  }
  const bool has_binaries = (i_bin != std::string::npos);
  if (!has_binaries) i_bin = i_bnd;  // lp_lib.parse falls back to the bounds line

  // 1) bounds section
  Defs defs;
  for (std::size_t i = i_bnd; i < i_end && i < lines.size(); ++i) {
    bound_line(lines[i], defs);
  }

  // 2) binaries section clamps whatever it names
  for (std::size_t i = i_bin + 1; i < i_end && i < lines.size(); ++i) {
    for (const std::string& v : split_ws(lines[i])) {
      Defs::Entry& e = defs.ensure_free_default(v);
      e.lower = std::max(e.lower, 0.0);
      e.upper = std::min(e.upper, 1.0);
    }
  }

  // 3) objective
  std::string obj_buf;
  for (std::size_t i = i_min + 1; i < i_sub; ++i) {
    if (!obj_buf.empty()) obj_buf += ' ';
    obj_buf += strip(lines[i]);
  }
  const std::size_t colon = obj_buf.find(':');
  if (colon != std::string::npos) obj_buf = obj_buf.substr(colon + 1);

  // obj[name] += coef, keeping first-appearance order
  std::vector<std::pair<std::string, double>> obj_terms;
  std::unordered_map<std::string, std::size_t> obj_pos;
  for (const Term& t : terms(obj_buf)) {
    const auto it = obj_pos.find(t.name);
    if (it == obj_pos.end()) {
      obj_pos.emplace(t.name, obj_terms.size());
      obj_terms.emplace_back(t.name, t.coef);
    } else {
      obj_terms[it->second].second += t.coef;
    }
  }
  for (const auto& kv : obj_terms) {
    defs.ensure_zero_default(kv.first);
    out.objective[kv.first] = kv.second;
  }

  // 4) constraint blocks
  std::vector<std::vector<std::string>> blocks;
  {
    bool open = false;
    std::vector<std::string> cur;
    for (std::size_t i = i_sub + 1; i < i_bnd && i < lines.size(); ++i) {
      const std::string s = strip(lines[i]);
      if (s.empty()) continue;
      std::string body;
      if (block_header(s, body)) {
        if (open) blocks.push_back(cur);
        cur.clear();
        cur.push_back(body);
        open = true;
      } else if (open) {
        cur.push_back(s);
      }
    }
    if (open) blocks.push_back(cur);
  }

  struct RawCons {
    char sense = '<';
    double rhs = 0.0;
    std::vector<Term> body;
  };
  std::vector<RawCons> raws;
  raws.reserve(blocks.size());
  for (const auto& body_lines : blocks) {
    std::string text;
    for (const std::string& piece : body_lines) {
      if (!text.empty()) text += ' ';
      text += piece;
    }
    // first of "<=", ">=", "=" scanning left to right
    std::size_t pos = std::string::npos;
    char sense = '<';
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '<' && i + 1 < text.size() && text[i + 1] == '=') { pos = i; sense = '<'; break; }
      if (text[i] == '>' && i + 1 < text.size() && text[i + 1] == '=') { pos = i; sense = '>'; break; }
      if (text[i] == '=') { pos = i; sense = '='; break; }
    }
    RawCons rc;
    rc.sense = sense;
    if (pos == std::string::npos) {
      rc.rhs = 0.0;
      rc.body = terms(text);
    } else {
      const std::string rhs_txt = strip(text.substr(pos + (sense == '=' ? 1 : 2)));
      const std::vector<std::string> toks = split_ws(rhs_txt);
      rc.rhs = toks.empty() ? 0.0 : tonum(toks[0]);
      rc.body = terms(text.substr(0, pos));
    }
    raws.push_back(std::move(rc));
  }

  // constraint names join the column space after the objective names
  for (const RawCons& rc : raws) {
    for (const Term& t : rc.body) defs.ensure_zero_default(t.name);
  }

  // 5) materialise columns
  out.varnames.reserve(defs.entries().size());
  out.lower.reserve(defs.entries().size());
  out.upper.reserve(defs.entries().size());
  out.c.assign(defs.entries().size(), 0.0);
  for (std::size_t k = 0; k < defs.entries().size(); ++k) {
    const Defs::Entry& e = defs.entries()[k];
    out.varnames.push_back(e.name);
    out.index.emplace(e.name, static_cast<int>(k));
    out.lower.push_back(e.lower);
    out.upper.push_back(e.upper);
  }
  for (const auto& kv : out.objective) {
    const int col = out.column(kv.first);
    if (col >= 0) out.c[static_cast<std::size_t>(col)] = kv.second;
  }

  // 6) constraint rows
  out.constraints.reserve(raws.size());
  for (const RawCons& rc : raws) {
    LpConstraint c;
    c.sense = rc.sense;
    c.rhs = rc.rhs;
    c.terms.reserve(rc.body.size());
    for (const Term& t : rc.body) {
      const int col = out.column(t.name);
      if (col < 0) continue;
      c.terms.emplace_back(col, t.coef);
    }
    out.constraints.push_back(std::move(c));
  }

  for (std::size_t k = 0; k < out.constraints.size(); ++k) {
    const LpConstraint& c = out.constraints[k];
    if (c.terms.empty()) continue;
    const int row = static_cast<int>(k);
    if (c.sense == '<') {
      out.ub_rows.push_back(row);
      out.ub_rhs.push_back(c.rhs);
    } else if (c.sense == '>') {
      // lp_lib.parse negates the row so the solver only sees "<=" rows
      for (auto& term : out.constraints[k].terms) term.second = -term.second;
      out.ub_rows.push_back(row);
      out.ub_rhs.push_back(-c.rhs);
    } else {
      out.eq_rows.push_back(row);
      out.eq_rhs.push_back(c.rhs);
    }
  }
  out.has_binaries_ = has_binaries;
  return true;
}

}  // namespace ocis_lp_seed

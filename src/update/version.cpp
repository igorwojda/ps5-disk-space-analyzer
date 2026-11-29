// SPDX-License-Identifier: GPL-3.0-or-later
#include "update/version.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace {

// Digit runs compare as numbers, everything else byte by byte.
int NaturalCompare(const std::string& a, const std::string& b) {
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j])) {
      size_t ie = i, je = j;
      while (ie < a.size() && isdigit((unsigned char)a[ie])) ie++;
      while (je < b.size() && isdigit((unsigned char)b[je])) je++;
      std::string x = a.substr(i, ie - i), y = b.substr(j, je - j);
      x.erase(0, std::min(x.find_first_not_of('0'), x.size()));
      y.erase(0, std::min(y.find_first_not_of('0'), y.size()));
      if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
      if (int c = x.compare(y)) return c < 0 ? -1 : 1;
      i = ie;
      j = je;
    } else {
      if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j] ? -1 : 1;
      i++;
      j++;
    }
  }
  if (i < a.size()) return 1;
  if (j < b.size()) return -1;
  return 0;
}

std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t pos = 0;
  for (;;) {
    size_t at = s.find(sep, pos);
    out.push_back(s.substr(pos, at == std::string::npos ? std::string::npos : at - pos));
    if (at == std::string::npos) break;
    pos = at + 1;
  }
  return out;
}

bool AllDigits(const std::string& s) {
  if (s.empty()) return false;
  for (char c : s)
    if (!isdigit((unsigned char)c)) return false;
  return true;
}

}  // namespace

std::string StripV(std::string v) {
  if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
  return v;
}

int CompareVersions(const std::string& a_in, const std::string& b_in) {
  std::string a = StripV(a_in), b = StripV(b_in);
  a = a.substr(0, a.find('+'));  // build metadata does not count
  b = b.substr(0, b.find('+'));
  size_t ad = a.find('-'), bd = b.find('-');
  std::string acore = a.substr(0, ad), bcore = b.substr(0, bd);
  std::string apre = ad == std::string::npos ? "" : a.substr(ad + 1);
  std::string bpre = bd == std::string::npos ? "" : b.substr(bd + 1);

  auto ac = Split(acore, '.'), bc = Split(bcore, '.');
  for (size_t i = 0; i < 3; i++) {
    unsigned long x = i < ac.size() ? std::strtoul(ac[i].c_str(), nullptr, 10) : 0;
    unsigned long y = i < bc.size() ? std::strtoul(bc[i].c_str(), nullptr, 10) : 0;
    if (x != y) return x < y ? -1 : 1;
  }
  // A release is newer than any of its prereleases.
  if (apre.empty() || bpre.empty()) return apre.empty() == bpre.empty() ? 0 : apre.empty() ? 1 : -1;
  auto ap = Split(apre, '.'), bp = Split(bpre, '.');
  for (size_t i = 0; i < ap.size() && i < bp.size(); i++) {
    bool an = AllDigits(ap[i]), bn = AllDigits(bp[i]);
    if (an != bn) return an ? -1 : 1;  // numeric identifiers sort first
    if (int c = NaturalCompare(ap[i], bp[i])) return c;
  }
  if (ap.size() != bp.size()) return ap.size() < bp.size() ? -1 : 1;
  return 0;
}

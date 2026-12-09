/*
TGSpeechBox — Pre-eSpeak text transforms (numbers, dates, compounds, years).
Copyright 2025-2026 Tamas Geczy.
Licensed under the MIT License. See LICENSE for details.
*/

#include "text_prepare.h"
#include "dict_lookup.h"
#include "utf8.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

// Debug logging (set to 1 to enable, 0 to disable).
#define TPREP_DEBUG_LOG 0
#if TPREP_DEBUG_LOG
#include <cstdio>
static FILE* tprepLogFile() {
  static FILE* f = nullptr;
  if (!f) {
    const char* tmp = std::getenv("TEMP");
    if (!tmp) tmp = std::getenv("TMP");
    if (!tmp) tmp = "/tmp";
    std::string path = std::string(tmp) + "/tgsb_textprepare.log";
    f = std::fopen(path.c_str(), "a");
  }
  return f;
}
#define TPREP(...) do { FILE* _f = tprepLogFile(); if (_f) { std::fprintf(_f, __VA_ARGS__); std::fflush(_f); } } while(0)
#else
#define TPREP(...) ((void)0)
#endif

namespace nvsp_frontend {

namespace {

// Characters that eSpeak expands to spoken words (e.g. % -> "percent").
static bool isExpandedSymbol(char c) {
  switch (c) {
    case '%': case '$': case '#': case '+': case '&': case '@':
      return true;
    default:
      return false;
  }
}

// ── English month names for date ordinal insertion ──

static const char* const kEnglishMonths[] = {
  "january", "february", "march", "april", "may", "june",
  "july", "august", "september", "october", "november", "december",
  "jan", "feb", "mar", "apr", "jun", "jul", "aug", "sep", "sept", "oct", "nov", "dec"
};
static const int kNumMonthNames = sizeof(kEnglishMonths) / sizeof(kEnglishMonths[0]);

static bool isEnglishMonth(const std::string& word) {
  // Require first letter uppercase — "March 23" is a date, "march 23" may be a verb.
  if (word.empty() || !std::isupper(static_cast<unsigned char>(word[0]))) return false;
  std::string lower = word;
  for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (int i = 0; i < kNumMonthNames; ++i) {
    if (lower == kEnglishMonths[i]) return true;
  }
  return false;
}

static const char* ordinalSuffix(int n) {
  if (n >= 11 && n <= 13) return "th";
  switch (n % 10) {
    case 1: return "st";
    case 2: return "nd";
    case 3: return "rd";
    default: return "th";
  }
}

// ── Time expansion core ──

// True when a word of `words` follows text[pos], after spaces or none, and
// ends there.  The words are a pack's (twelveHourClockWords: "AM", "p.m."),
// matched as they are written; this code knows none of them.
static bool packWordFollows(const std::string& text, size_t pos,
                            const std::vector<std::string>& words) {
  if (words.empty()) return false;
  while (pos < text.size() && text[pos] == ' ') ++pos;
  for (const std::string& w : words) {
    if (w.empty() || text.compare(pos, w.size(), w) != 0) continue;
    const size_t end = pos + w.size();
    if (end >= text.size()) return true;
    // A letter or a digit goes on with another word: "Amsterdam", "AM2".
    const std::u32string next = utf8ToU32(std::string_view(text).substr(end, 4));
    if (!next.empty() && isPunctOrSpaceCodepoint(next[0])) return true;
  }
  return false;
}

static std::string expandTimeCore(const std::string& hourStr, int min,
                                  char minTens, char minOnes,
                                  const std::string& ohDigit,
                                  bool clockWordFollows) {
  // "10:00 AM" is "10 AM", not "10 o'clock AM" (#166).
  if (min == 0) return clockWordFollows ? hourStr : hourStr + " o'clock";
  if (minTens == '0') {
    std::string oh = ohDigit.empty() ? "oh" : ohDigit;
    return hourStr + " " + oh + " " + minOnes;
  }
  return hourStr + " " + minTens + minOnes;
}

}  // namespace

// ── Number expansion ──────────────────────────────────────────────────────
//
// Expand a numeric text word into its spoken-word components using
// language-pack YAML rules.  Returns empty vector if rules are disabled,
// the string isn't a pure integer, or the word lists are too short.
// Commas are stripped ("1,000" -> 1000).
// Leading zeros trigger digit-by-digit reading ("07" -> "zero seven").

std::vector<std::string> expandNumber(
    const std::string& numStr,
    const NumberExpansionRules& rules)
{
  if (!rules.enabled) return {};
  if (rules.digits.size() < 10 || rules.teens.size() < 10 || rules.tens.size() < 10)
    return {};

  // Strip commas.
  std::string cleaned;
  cleaned.reserve(numStr.size());
  for (char c : numStr) {
    if (c != ',') cleaned.push_back(c);
  }

  // Reject non-pure-digit strings (decimals, negatives -> Phase 2).
  if (cleaned.empty()) return {};
  for (unsigned char c : cleaned) {
    if (!std::isdigit(c)) return {};
  }

  // Leading zeros -> digit-by-digit (eSpeak behavior: "07" -> "zero seven").
  if (cleaned.size() > 1 && cleaned[0] == '0') {
    std::vector<std::string> result;
    for (char c : cleaned) {
      result.push_back(rules.digits[c - '0']);
    }
    return result;
  }

  // Parse as uint64.
  unsigned long long val = 0;
  try {
    val = std::stoull(cleaned);
  } catch (...) {
    return {};  // overflow or parse failure
  }

  if (val == 0) return { rules.digits[0] };  // "zero"

  // Two-digit expansion (1-99).
  auto expandTwoDigit = [&](unsigned int n, std::vector<std::string>& out) {
    if (n < 10) {
      out.push_back(rules.digits[n]);
    } else if (n < 20) {
      out.push_back(rules.teens[n - 10]);
    } else {
      out.push_back(rules.tens[n / 10]);
      if (n % 10 != 0) {
        out.push_back(rules.digits[n % 10]);
      }
    }
  };

  // Group expansion (1-999).
  auto expandGroup = [&](unsigned int n, std::vector<std::string>& out) {
    if (n >= 100) {
      out.push_back(rules.digits[n / 100]);
      out.push_back(rules.hundred);
      unsigned int rem = n % 100;
      if (rem > 0) {
        if (!rules.conjunction.empty())
          out.push_back(rules.conjunction);
        expandTwoDigit(rem, out);
      }
    } else {
      expandTwoDigit(n, out);
    }
  };

  // Beyond billions (trillions+), we don't have YAML words — return empty
  // so the caller falls back to eSpeak's alignment heuristics.
  // eSpeak handles up to septillion natively, so let it do the work.
  if (val > 999999999999ULL) return {};

  std::vector<std::string> result;

  struct Scale { unsigned long long divisor; const std::string* word; };
  Scale scales[] = {
    { 1000000000ULL, &rules.billion  },
    { 1000000ULL,    &rules.million  },
    { 1000ULL,       &rules.thousand },
  };

  for (const auto& s : scales) {
    if (val >= s.divisor && !s.word->empty()) {
      expandGroup(static_cast<unsigned int>(val / s.divisor), result);
      result.push_back(*s.word);
      val %= s.divisor;
    }
  }
  if (val > 0) {
    // British "and" between thousands+ and a sub-100 remainder.
    if (!result.empty() && val < 100 && !rules.conjunction.empty())
      result.push_back(rules.conjunction);
    expandGroup(static_cast<unsigned int>(val), result);
  }

  return result;
}

// ── Mixed token splitting ─────────────────────────────────────────────────
//
// Further split text words at digit->alpha boundaries and around symbols
// that eSpeak expands into spoken words.
// "25Increasing" -> ["25", "Increasing"]
// "100%"         -> ["100", "%"]
// Normal words like "bonus;" are left intact (stripPunct handles trailing).

void splitMixedTokens(std::vector<std::string>& words) {
  std::vector<std::string> result;
  result.reserve(words.size());
  for (const auto& w : words) {
    if (w.size() < 2) {
      result.push_back(w);
      continue;
    }

    size_t start = 0;
    for (size_t i = 1; i < w.size(); ++i) {
      unsigned char prev = static_cast<unsigned char>(w[i - 1]);
      unsigned char cur  = static_cast<unsigned char>(w[i]);

      bool split = false;
      // digit -> alpha: "25Increasing"
      if (std::isdigit(prev) && std::isalpha(cur)) split = true;
      // digit -> expanded symbol: "100%"
      if (std::isdigit(prev) && isExpandedSymbol(static_cast<char>(cur))) split = true;
      // expanded symbol -> alpha/digit: "%EXP", "%100"
      if (isExpandedSymbol(static_cast<char>(prev)) && (std::isalpha(cur) || std::isdigit(cur))) split = true;
      // comma between alpha and digit: "neelix,2649" -> "neelix" + "2649"
      if (prev == ',' && std::isdigit(cur)) split = true;
      if (std::isalpha(prev) && cur == ',') split = true;

      if (split) {
        result.push_back(w.substr(start, i - start));
        start = i;
      }
    }
    if (start < w.size()) {
      result.push_back(w.substr(start));
    }
  }
  words = std::move(result);
}

// ── Compound splitting ────────────────────────────────────────────────────

std::string splitCompoundsInText(
    const std::string& text,
    const std::unordered_map<std::string, std::vector<std::string>>& compoundMap)
{
  if (text.empty() || compoundMap.empty()) return text;

  std::string result;
  result.reserve(text.size() + 32);

  size_t i = 0;
  while (i < text.size()) {
    // Skip whitespace — copy as-is.
    if (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r') {
      result.push_back(text[i]);
      ++i;
      continue;
    }

    // Find the end of this word token.
    size_t wordStart = i;
    while (i < text.size() && text[i] != ' ' && text[i] != '\t' &&
           text[i] != '\n' && text[i] != '\r') {
      ++i;
    }
    std::string token = text.substr(wordStart, i - wordStart);

    // Strip leading and trailing punctuation for lookup.
    size_t lo = 0;
    while (lo < token.size() && std::ispunct(static_cast<unsigned char>(token[lo])))
      ++lo;
    size_t hi = token.size();
    while (hi > lo && std::ispunct(static_cast<unsigned char>(token[hi - 1])))
      --hi;

    if (lo >= hi) {
      // All punctuation — just emit.
      result += token;
      continue;
    }

    std::string core = token.substr(lo, hi - lo);
    std::string key = core;
    for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    auto it = compoundMap.find(key);
    if (it == compoundMap.end()) {
      result += token;
      continue;
    }

    // Found compound.  Replace core with halves joined by spaces.
    // Preserve leading/trailing punctuation.
    const auto& halves = it->second;

    // Preserve original casing of first letter if the source was capitalized.
    // For simplicity, just emit the halves as lowercase (eSpeak is case-insensitive
    // for phonemization purposes).
    result += token.substr(0, lo);  // leading punctuation
    for (size_t h = 0; h < halves.size(); ++h) {
      if (h > 0) result.push_back('\x1F');  // Unit Separator — not space
      result += halves[h];
    }
    result += token.substr(hi);  // trailing punctuation

    TPREP("  splitCompound: \"%s\" -> halves[%zu]\n", token.c_str(), halves.size());
  }

  return result;
}

// ── English date ordinals ─────────────────────────────────────────────────
//
// "June 6" -> "June 6th", "6 June" -> "6th June"
// Only bare numbers 1-31 adjacent to a month name.

std::string insertDateOrdinals(const std::string& text) {
  // Split into whitespace-separated tokens, preserving whitespace.
  struct Tok { std::string s; bool isWs; };
  std::vector<Tok> toks;
  size_t i = 0;
  while (i < text.size()) {
    size_t start = i;
    bool ws = (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r');
    if (ws) {
      while (i < text.size() && (text[i] == ' ' || text[i] == '\t' ||
             text[i] == '\n' || text[i] == '\r')) ++i;
    } else {
      while (i < text.size() && text[i] != ' ' && text[i] != '\t' &&
             text[i] != '\n' && text[i] != '\r') ++i;
    }
    toks.push_back({text.substr(start, i - start), ws});
  }

  // Look for month + bare number or bare number + month patterns.
  bool changed = false;
  for (size_t t = 0; t < toks.size(); ++t) {
    if (toks[t].isWs) continue;

    // Check if this token is a bare number 1-31 (no existing suffix).
    const std::string& s = toks[t].s;
    // Strip trailing punctuation for the digit check.
    size_t numEnd = s.size();
    while (numEnd > 0 && std::ispunct(static_cast<unsigned char>(s[numEnd - 1])) &&
           !std::isdigit(static_cast<unsigned char>(s[numEnd - 1]))) --numEnd;
    if (numEnd == 0) continue;

    bool allDigits = true;
    for (size_t c = 0; c < numEnd; ++c) {
      if (!std::isdigit(static_cast<unsigned char>(s[c]))) { allDigits = false; break; }
    }
    if (!allDigits) continue;

    int val = std::atoi(s.substr(0, numEnd).c_str());
    if (val < 1 || val > 31) continue;

    // Already has ordinal suffix? (e.g. "6th", "1st")
    if (numEnd < s.size()) {
      std::string trail = s.substr(numEnd);
      std::string trailLower = trail;
      for (auto& c : trailLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (trailLower == "st" || trailLower == "nd" || trailLower == "rd" || trailLower == "th") continue;
    }

    // Look for adjacent month.  Only "month number" (backward) is safe.
    // "number month" (forward) causes false positives like "column 2 March".
    auto prevIsMonth = [&]() -> bool {
      size_t j = t - 1;
      if (j >= toks.size()) return false;
      if (toks[j].isWs && j > 0) --j;
      if (j >= toks.size() || toks[j].isWs) return false;
      return isEnglishMonth(toks[j].s);
    };

    if (prevIsMonth()) {
      // Insert ordinal suffix after the digits, before trailing punctuation.
      // Use the parsed int to strip leading zeros ("06" -> "6th").
      const char* suf = ordinalSuffix(val);
      toks[t].s = std::to_string(val) + suf + s.substr(numEnd);
      changed = true;
      TPREP("  dateOrdinal: \"%s\" -> \"%s\"\n", s.c_str(), toks[t].s.c_str());
    }
  }

  if (!changed) return text;

  std::string result;
  result.reserve(text.size() + 32);
  for (const auto& tok : toks) result += tok.s;
  return result;
}

// ── Time expansion ────────────────────────────────────────────────────────
//
// Expand time patterns so eSpeak reads times naturally:
//   "6:03"       -> "6 oh 3"    (raw colon — Android/iOS/SAPI)
//   "6 colon 03" -> "6 oh 3"    (NVDA-expanded punctuation)
//   "12:45"      -> "12 45"     (two-digit minute)
//   "5:00"       -> "5 o'clock"
//   "08:15"      -> "8 15"      (the hour's leading zero is not read, #166)
//   "10:00:00"   unchanged      (seconds: left to the phonemizer, #166)
//   "10:00 AM"   -> "10 AM"     (a word of the pack's twelveHourClockWords
//                                follows the full hour, #166)
// Handles both raw ":" and NVDA's "colon" expansion.

std::string expandTimes(const std::string& text, const std::string& ohDigit,
                        const std::vector<std::string>& twelveHourClockWords) {
  auto isDigitAt = [&](size_t p) {
    return p < text.size() && std::isdigit(static_cast<unsigned char>(text[p]));
  };
  // A further field after the minutes that end at p, or before the hour that
  // starts at p: "10:00:00" and "1:02:03" are a time with seconds or a
  // duration, not hours and minutes with something after them (#166).
  auto fieldAfter = [&](size_t p) {
    if (p < text.size() && text[p] == ':') return isDigitAt(p + 1);
    return p < text.size() && text.compare(p, 7, " colon ") == 0 && isDigitAt(p + 7);
  };
  auto fieldBefore = [&](size_t p) {
    if (p >= 2 && text[p - 1] == ':') return isDigitAt(p - 2);
    return p >= 8 && text.compare(p - 7, 7, " colon ") == 0 && isDigitAt(p - 8);
  };
  // "08" is read "8"; midnight's "00" stays as written.
  auto hourText = [&](size_t start, size_t len, int hour) {
    if (len == 2 && text[start] == '0' && hour != 0) return text.substr(start + 1, 1);
    return text.substr(start, len);
  };

  std::string result;
  result.reserve(text.size() + 16);
  size_t i = 0;
  while (i < text.size()) {
    if (std::isdigit(static_cast<unsigned char>(text[i]))) {
      size_t numStart = i;
      while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) ++i;
      size_t hourLen = i - numStart;

      if (hourLen <= 2 && !fieldBefore(numStart)) {
        // Try raw colon: "6:03"
        if (i < text.size() && text[i] == ':' &&
            i + 2 < text.size() &&
            std::isdigit(static_cast<unsigned char>(text[i + 1])) &&
            std::isdigit(static_cast<unsigned char>(text[i + 2])) &&
            (i + 3 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i + 3]))) &&
            !fieldAfter(i + 3)) {
          int hour = std::atoi(text.substr(numStart, hourLen).c_str());
          int min  = (text[i + 1] - '0') * 10 + (text[i + 2] - '0');
          if (hour <= 23 && min <= 59) {
            std::string hourStr = hourText(numStart, hourLen, hour);
            result += expandTimeCore(hourStr, min, text[i + 1], text[i + 2], ohDigit,
                                     packWordFollows(text, i + 3, twelveHourClockWords));
            TPREP("  timeExpand(raw): \"%s\" -> ...\n",
                  text.substr(numStart, (i + 3) - numStart).c_str());
            i += 3;
            continue;
          }
        }

        // Try NVDA-expanded: "6 colon 03" (space + "colon" + space + 2 digits)
        if (i + 9 <= text.size() &&
            text.substr(i, 7) == " colon " &&
            std::isdigit(static_cast<unsigned char>(text[i + 7])) &&
            std::isdigit(static_cast<unsigned char>(text[i + 8])) &&
            (i + 9 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i + 9]))) &&
            !fieldAfter(i + 9)) {
          int hour = std::atoi(text.substr(numStart, hourLen).c_str());
          int min  = (text[i + 7] - '0') * 10 + (text[i + 8] - '0');
          if (hour <= 23 && min <= 59) {
            std::string hourStr = hourText(numStart, hourLen, hour);
            result += expandTimeCore(hourStr, min, text[i + 7], text[i + 8], ohDigit,
                                     packWordFollows(text, i + 9, twelveHourClockWords));
            TPREP("  timeExpand(nvda): \"%s\" -> ...\n",
                  text.substr(numStart, (i + 9) - numStart).c_str());
            i += 9;
            continue;
          }
        }
      }

      result += text.substr(numStart, i - numStart);
      continue;
    }
    result += text[i];
    ++i;
  }
  return result;
}

// ── Hyphenated number separation ──────────────────────────────────────────
//
// Separate digit-hyphen-digit so year splitting can process both halves.
// Does NOT insert a connector word — the platform's punctuation
// announcement handles the dash/hyphen.  Avoids ambiguity in math
// ("5-3") or scores where "to" would mislead.
//
// "2024-2025"      -> "2024 2025"      (raw — Android/iOS/SAPI)
// "2024 dash-2025" -> "2024 dash 2025" (NVDA — just unstick the number)

std::string separateHyphenatedNumbers(const std::string& text) {
  std::string result;
  result.reserve(text.size() + 16);
  for (size_t i = 0; i < text.size(); ++i) {
    // Raw hyphen between digits: "2024-2025" -> "2024 2025"
    if (text[i] == '-' && i > 0 && i + 1 < text.size() &&
        std::isdigit(static_cast<unsigned char>(text[i - 1])) &&
        std::isdigit(static_cast<unsigned char>(text[i + 1]))) {
      result += ' ';
      TPREP("  hyphenSep(raw): at %zu\n", i);
      continue;
    }
    // NVDA-expanded: "dash-2025" — unstick the digit from "dash-"
    // so "2024 dash-2025" -> "2024 dash 2025" and year splitting
    // can process "2025" as a standalone token.
    if (text[i] == '-' && i >= 4 &&
        text[i - 4] == 'd' && text[i - 3] == 'a' &&
        text[i - 2] == 's' && text[i - 1] == 'h' &&
        i + 1 < text.size() &&
        std::isdigit(static_cast<unsigned char>(text[i + 1]))) {
      result += ' ';
      TPREP("  hyphenSep(nvda): at %zu\n", i);
      continue;
    }
    result += text[i];
  }
  return result;
}

// ── Year splitting ────────────────────────────────────────────────────────
//
// Split 4-digit numbers into two 2-digit pairs so eSpeak reads them
// as digit pairs: "1995" -> "19 95" ("nineteen ninety-five").
// Only pure 4-digit tokens (no leading zeros, not part of a larger number).

std::string splitYears(const std::string& text, const std::string& ohDigit) {
  struct Tok { std::string s; bool isWs; };
  std::vector<Tok> toks;
  size_t i = 0;
  while (i < text.size()) {
    size_t start = i;
    bool ws = (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r');
    if (ws) {
      while (i < text.size() && (text[i] == ' ' || text[i] == '\t' ||
             text[i] == '\n' || text[i] == '\r')) ++i;
    } else {
      while (i < text.size() && text[i] != ' ' && text[i] != '\t' &&
             text[i] != '\n' && text[i] != '\r') ++i;
    }
    toks.push_back({text.substr(start, i - start), ws});
  }

  bool changed = false;
  for (auto& tok : toks) {
    if (tok.isWs) continue;

    // Strip trailing punctuation to find the numeric core.
    const std::string& s = tok.s;
    size_t numEnd = s.size();
    while (numEnd > 0 && std::ispunct(static_cast<unsigned char>(s[numEnd - 1])) &&
           !std::isdigit(static_cast<unsigned char>(s[numEnd - 1]))) --numEnd;

    // Strip leading punctuation too.
    size_t numStart = 0;
    while (numStart < numEnd && std::ispunct(static_cast<unsigned char>(s[numStart])) &&
           !std::isdigit(static_cast<unsigned char>(s[numStart]))) ++numStart;

    size_t numLen = numEnd - numStart;
    if (numLen != 4) continue;

    // Must be exactly 4 digits.
    bool allDigits = true;
    for (size_t c = numStart; c < numEnd; ++c) {
      if (!std::isdigit(static_cast<unsigned char>(s[c]))) { allDigits = false; break; }
    }
    if (!allDigits) continue;

    // Don't split if first pair starts with 0 (e.g. "0512").
    if (s[numStart] == '0') continue;

    // Don't split when the second pair is "00" — "4000" should be
    // "four thousand", not "forty oh zero".
    if (s[numStart + 2] == '0' && s[numStart + 3] == '0') continue;

    // Don't split "20XX" when XX is 01-09 — eSpeak says "two thousand one"
    // which is more natural than "twenty oh one".  But DO split other
    // centuries: "1708" -> "17 oh eight", "3709" -> "37 oh nine".
    if (s[numStart] == '2' && s[numStart + 1] == '0' && s[numStart + 2] == '0') continue;

    // Split: "1995" -> "19 95", "3709" -> "37 oh nine"
    // When the second pair has a leading zero (e.g. "09") and the
    // language pack provides an ohDigit word, use it instead of
    // letting eSpeak read "zero" — matches natural English year/number
    // pronunciation (Eloquence-style).  Non-English packs leave ohDigit
    // empty to skip this.
    std::string secondPair;
    if (s[numStart + 2] == '0' && !ohDigit.empty()) {
      secondPair = ohDigit + " " + s.substr(numStart + 3, 1);
    } else {
      secondPair = s.substr(numStart + 2, 2);
    }
    std::string split = s.substr(0, numStart)
        + s.substr(numStart, 2) + " " + secondPair
        + s.substr(numEnd);
    TPREP("  yearSplit: \"%s\" -> \"%s\"\n", s.c_str(), split.c_str());
    tok.s = split;
    changed = true;
  }

  if (!changed) return text;

  std::string result;
  result.reserve(text.size() + 32);
  for (const auto& tok : toks) result += tok.s;
  return result;
}

// ---------------------------------------------------------------------------
// Spanish capitals and "tw" (#146)
// ---------------------------------------------------------------------------

namespace {

bool isSpanishVowel(char32_t c) {
  switch (c) {
    case U'a': case U'e': case U'i': case U'o': case U'u':
    case U'\u00E1': case U'\u00E9': case U'\u00ED': case U'\u00F3': case U'\u00FA': case U'\u00FC':
      return true;
    default:
      return false;
  }
}

bool isLetterCodepoint(char32_t c) {
  return c != 0 && !isPunctOrSpaceCodepoint(c) && !(c >= U'0' && c <= U'9');
}

bool isUpperCodepoint(char32_t c) { return foldCodepointLower(c) != c; }

// Spanish syllable onsets of two letters.
bool isTwoLetterOnset(char32_t a, char32_t b) {
  static const char* const kOnsets[] = {"ch", "ll", "rr", "qu", "gu", "pl", "pr", "bl", "br", "fl",
                                        "fr", "cl", "cr", "gl", "gr", "tr", "dr", "kl", "kr", "tl"};
  for (const char* o : kOnsets)
    if (a == static_cast<char32_t>(o[0]) && b == static_cast<char32_t>(o[1])) return true;
  return false;
}

// Two consonants that may close a Spanish syllable.
bool isTwoLetterCoda(char32_t a, char32_t b) {
  static const char* const kCodas[] = {"ns", "bs", "rs", "ls", "ds", "ps", "ks", "st"};
  for (const char* o : kCodas)
    if (a == static_cast<char32_t>(o[0]) && b == static_cast<char32_t>(o[1])) return true;
  return false;
}

// Can Spanish syllables carry this lowercase word?  Each syllable: an onset of
// none, one consonant or a two-letter onset; vowels; then the consonants up to
// the next vowel split into a coda (none, one, or a two-letter coda) and the
// next onset.  The word's last coda: one consonant or a two-letter coda.
bool spanishCanPronounce(const std::u32string& w) {
  const size_t n = w.size();
  size_t i = 0;
  auto consonantRun = [&](size_t from) {
    size_t k = from;
    while (k < n && !isSpanishVowel(w[k])) ++k;
    return k - from;
  };
  // The word's onset.
  const size_t lead = consonantRun(0);
  if (lead > 2 || (lead == 2 && !isTwoLetterOnset(w[0], w[1]))) return false;
  i = lead;
  bool sawVowel = false;
  while (i < n) {
    if (!isSpanishVowel(w[i])) return false;
    while (i < n && isSpanishVowel(w[i])) ++i;
    sawVowel = true;
    const size_t run = consonantRun(i);
    if (i + run == n) {  // the word's last coda
      if (run == 0 || run == 1) return true;
      return run == 2 && isTwoLetterCoda(w[i], w[i + 1]);
    }
    // Between vowels: coda + onset.
    bool ok = false;
    for (size_t coda = 0; coda <= 2 && coda <= run && !ok; ++coda) {
      const size_t onset = run - coda;
      const bool codaOk = coda < 2 || isTwoLetterCoda(w[i], w[i + 1]);
      const bool onsetOk = onset <= 1 || (onset == 2 && isTwoLetterOnset(w[i + coda], w[i + coda + 1]));
      ok = codaOk && onsetOk;
    }
    if (!ok) return false;
    i += run;
  }
  return sawVowel;
}

bool isRomanNumeral(const std::u32string& w) {
  for (char32_t c : w)
    if (c != U'I' && c != U'V' && c != U'X' && c != U'L' && c != U'C' && c != U'D' && c != U'M') return false;
  return true;
}

// The word around position i: [start, end) over letters.
void wordAround(const std::u32string& u, size_t i, size_t& start, size_t& end) {
  start = i;
  while (start > 0 && isLetterCodepoint(u[start - 1])) --start;
  end = i;
  while (end < u.size() && isLetterCodepoint(u[end])) ++end;
}

// A word the pronunciation dictionary has is the dictionary's: a rewrite
// before it would hide the word from its entry (#231).
bool inDictionary(const PronDict* dict, const std::u32string& word) {
  return dict && dictHasEntry(u32ToUtf8(word), *dict);
}

}  // namespace

std::string twBeforeVowelAsTu(const std::string& text, const PronDict* dict) {
  std::u32string u = utf8ToU32(text);
  bool changed = false;
  for (size_t i = 0; i + 2 < u.size(); ++i) {
    const char32_t t = u[i], w = u[i + 1], v = u[i + 2];
    if (!((t == U't' || t == U'T') && (w == U'w' || w == U'W') && isSpanishVowel(foldCodepointLower(v)))) continue;
    // Only where "tw" starts a word: eSpeak NG spells it there ("Twain" ->
    // "T wain") and reads it inside a word ("software", "network").
    if (i > 0 && isLetterCodepoint(u[i - 1])) continue;
    size_t start = 0, end = 0;
    wordAround(u, i, start, end);
    if (inDictionary(dict, u.substr(start, end - start))) continue;
    u[i + 1] = (w == U'W') ? U'U' : U'u';
    changed = true;
  }
  return changed ? u32ToUtf8(u) : text;
}

std::string pronounceableCapsAsWords(const std::string& text, const PronDict* dict) {
  std::u32string u = utf8ToU32(text);
  bool changed = false;
  size_t i = 0;
  while (i < u.size()) {
    if (!isLetterCodepoint(u[i])) {
      ++i;
      continue;
    }
    size_t end = i;
    while (end < u.size() && isLetterCodepoint(u[end])) ++end;
    // The all-caps tail of the word: the whole word, or what follows its last
    // lowercase letter ("WinRAR" -> "RAR").
    size_t capsStart = end;
    while (capsStart > i && isUpperCodepoint(u[capsStart - 1])) --capsStart;
    const size_t capsLen = end - capsStart;
    if (capsLen >= 2 && !inDictionary(dict, u.substr(i, end - i))) {
      const std::u32string caps = u.substr(capsStart, capsLen);
      std::u32string lower;
      for (char32_t c : caps) lower.push_back(foldCodepointLower(c));
      if (!isRomanNumeral(caps) && spanishCanPronounce(lower)) {
        u.replace(capsStart, capsLen, lower);
        changed = true;
      }
    }
    i = end;
  }
  return changed ? u32ToUtf8(u) : text;
}

std::string initialYBeforeConsonantAsI(const std::string& text) {
  auto isAsciiLetter = [](unsigned char c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; };
  std::string out = text;
  for (size_t i = 0; i + 1 < out.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(out[i]);
    if (c != 'y' && c != 'Y') continue;
    // Word-initial: nothing before it that belongs to a word.
    if (i > 0) {
      const unsigned char p = static_cast<unsigned char>(out[i - 1]);
      if (isAsciiLetter(p) || (p >= '0' && p <= '9') || p >= 0x80 || p == '\'' || p == '-') continue;
    }
    const unsigned char n = static_cast<unsigned char>(out[i + 1]);
    if (n < 'a' || n > 'z') continue;  // a lowercase ASCII letter follows...
    if (n == 'a' || n == 'e' || n == 'i' || n == 'o' || n == 'u' || n == 'y') continue;  // ...a consonant
    out[i] = (c == 'Y') ? 'I' : 'i';
  }
  return out;
}

// ---------------------------------------------------------------------------
// Clause splitting (#133)
// ---------------------------------------------------------------------------

namespace {

constexpr char32_t kEnd = 0;

// The codepoint at byte i and its length; malformed bytes read as one byte.
char32_t decodeAt(std::string_view s, size_t i, size_t& len) {
  if (i >= s.size()) { len = 0; return kEnd; }
  const unsigned char c = static_cast<unsigned char>(s[i]);
  size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
  if (i + n > s.size()) n = 1;
  char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (size_t k = 1; k < n; ++k) {
    const unsigned char cc = static_cast<unsigned char>(s[i + k]);
    if ((cc & 0xC0) != 0x80) { len = 1; return c; }
    cp = (cp << 6) | (cc & 0x3F);
  }
  len = n;
  return cp;
}

// The codepoint that ends just before byte i.
char32_t decodeBefore(std::string_view s, size_t i, size_t floor, size_t& start) {
  if (i <= floor) { start = i; return kEnd; }
  size_t b = i - 1;
  while (b > floor && (static_cast<unsigned char>(s[b]) & 0xC0) == 0x80) --b;
  size_t len = 0;
  start = b;
  return decodeAt(s, b, len);
}

bool isClauseSpace(char32_t c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0xA0 || c == 0x2028 ||
         c == 0x2029 || c == 0x202F;
}

bool isCloser(char32_t c) {
  return c == ')' || c == ']' || c == '"' || c == '\'' || c == 0x2019 || c == 0x201D;
}

bool isAsciiDigit(char32_t c) { return c >= '0' && c <= '9'; }

bool isWordCodepoint(char32_t c) { return c != kEnd && !isPunctOrSpaceCodepoint(c); }

bool isEndMark(char32_t c) {
  return c == '.' || c == '?' || c == '!' || c == ',' || c == ':' || c == ';' || c == 0x2026;
}

// Whether the bracket closing at byte i closes one that set something off:
// an opening bracket at the start of the text or after a space, however many
// clauses back (#141: a comma inside the parentheses starts a new clause).
// "f(x)" and "word(s)" set nothing off.
//
// Found by walking back from the closing bracket to the one it closes, over
// the pairs in between.  Reading forward from the start of the text for
// every closing bracket made a long text with many of them slow to split, by
// the square of its length (#171).  Brackets are ASCII and an ASCII byte is
// never part of a longer character, so the walk back is over bytes.
bool closesSetOffBracket(std::string_view text, size_t i) {
  size_t closed = 0;  // closing brackets passed whose opening ones are further back
  size_t k = i;
  while (k > 0) {
    const char b = text[--k];
    if (b == ')' || b == ']') {
      ++closed;
    } else if (b == '(' || b == '[') {
      if (closed > 0) {
        --closed;
        continue;
      }
      // The opening bracket.  What stands before it, as the text reads from
      // its start: the nearest ASCII byte back is a place to read on from.
      if (k == 0) return true;
      size_t p = k;
      while (p > 0 && static_cast<unsigned char>(text[p - 1]) >= 0x80) --p;
      char32_t prev = static_cast<unsigned char>(text[k - 1]);
      size_t len = 0;
      while (p < k) {
        prev = decodeAt(text, p, len);
        p += len;
      }
      // (kEnd is also what a NUL byte reads as; it counted as the start.)
      return prev == kEnd || isClauseSpace(prev) || prev == '(' || prev == '[';
    }
  }
  return false;
}

// A clause that ends in mark c: its type and pause class.
char markType(char32_t c) { return c == 0x2026 ? '.' : static_cast<char>(c); }
int markPause(char32_t c) { return c == ',' ? 1 : 2; }

}  // namespace

bool nextClause(std::string_view text, size_t pos, ClauseSpan& out) {
  const size_t n = text.size();
  size_t len = 0;
  while (pos < n && isClauseSpace(decodeAt(text, pos, len))) pos += len;
  if (pos >= n) return false;

  const size_t start = pos;
  bool hasContent = false;
  bool onlyDigits = true;  // the clause so far is a number (a list number, with its dot)
  char32_t prev = kEnd;

  auto finish = [&](size_t end, size_t next, char type, int pauseClass) {
    size_t e = end;
    size_t b = 0;
    while (e > start && isClauseSpace(decodeBefore(text, e, start, b))) e = b;
    out.start = start;
    out.end = e;
    out.next = next;
    out.type = type;
    out.pauseClass = pauseClass;
    return true;
  };

  size_t i = start;
  while (i < n) {
    const char32_t c = decodeAt(text, i, len);
    const size_t j = i + len;
    size_t nextLen = 0;
    const char32_t next = decodeAt(text, j, nextLen);

    if (isEndMark(c)) {
      const bool digitDot = c == '.' && isAsciiDigit(prev);
      // A number that opens a clause and ends in a dot numbers a list
      // ("01. Cast me into oblivion", #141); after anything else a digit's dot
      // stays an ordinal ("am 3. Mai").  Four or more digits before a
      // lowercase word are a year in a sentence that goes on, as Hungarian
      // writes its dates ("2024. március 15-én érkezett.", #159); eSpeak NG
      // does not end a clause there either.
      if (digitDot && onlyDigits && isClauseSpace(next)) {
        size_t k = j;
        size_t kLen = 0;
        char32_t word = decodeAt(text, k, kLen);
        while (isClauseSpace(word)) {
          k += kLen;
          word = decodeAt(text, k, kLen);
        }
        const bool year = i - start >= 4 && isLowerCodepoint(word);
        if (!year) return finish(j, j, '.', 2);
      }
      if (!digitDot && !isEndMark(next)) {
        size_t k = j;
        size_t kLen = 0;
        char32_t after = decodeAt(text, k, kLen);
        while (isCloser(after)) {
          k += kLen;
          after = decodeAt(text, k, kLen);
        }
        const bool ellipsis = c == 0x2026 || (c == '.' && prev == '.');
        if (after == kEnd || isClauseSpace(after) || (ellipsis && k == j && isWordCodepoint(after)))
          return finish(k, k, markType(c), markPause(c));
      }
    } else if (c == 0x2014 || c == 0x2013) {  // em and en dash
      const bool range = c == 0x2013 && isAsciiDigit(prev) && isAsciiDigit(next);
      if (hasContent && !range) return finish(j, j, ',', 1);
    } else if (c == '-') {
      if (next == '-') {
        const size_t k = j + nextLen;
        size_t afterLen = 0;
        const char32_t after = decodeAt(text, k, afterLen);
        const bool spaced = isClauseSpace(prev) && (after == kEnd || isClauseSpace(after));
        const bool joined = isWordCodepoint(prev) && isWordCodepoint(after);
        if (hasContent && (spaced || joined)) return finish(k, k, ',', 1);
        prev = '-';
        i = k;
        continue;
      }
      if (hasContent && isClauseSpace(prev) && (next == kEnd || isClauseSpace(next)))
        return finish(j, j, ',', 1);
    } else if (c == '(' || c == '[') {
      if (hasContent && isClauseSpace(prev)) return finish(i, i, ',', 1);
    } else if (c == ')' || c == ']') {
      if (i > start && (next == kEnd || isClauseSpace(next)) && closesSetOffBracket(text, i))
        return finish(j, j, ',', 1);
    } else if (c == 0xBF || c == 0xA1) {  // Spanish inverted question and exclamation marks
      if (hasContent) return finish(i, i, ',', 1);
    }

    if (isWordCodepoint(c)) hasContent = true;
    if (!isAsciiDigit(c)) onlyDigits = false;
    prev = c;
    i = j;
  }

  // The text ran out: the clause takes the type of the mark it ends with,
  // closing quotes and brackets aside, and has no pause when it ends in none.
  size_t e = n;
  size_t b = 0;
  char32_t last = decodeBefore(text, e, start, b);
  while (e > start && (isClauseSpace(last) || isCloser(last))) {
    e = b;
    last = decodeBefore(text, e, start, b);
  }
  if (isEndMark(last)) return finish(n, n, markType(last), markPause(last));
  return finish(n, n, '.', 0);
}

double clausePauseMs(int pauseClass, int pauseMode) {
  if (pauseMode <= 0 || pauseClass <= 0) return 0.0;
  const bool longPauses = pauseMode >= 2;
  if (pauseClass == 1) return longPauses ? 50.0 : 25.0;
  return longPauses ? 60.0 : 35.0;
}

// Speakers shorten their pauses as they speed up and lengthen them as they
// slow down.  Pause duration follows speaking rate in six languages read at
// five rates (Werner, Trouvain & Möbius 2022, Speech Prosody).  In six
// European languages read at three rates, fast readers drop their longest
// pauses and the average pause is shorter, while slow readers mostly pause
// more often (Demol, Verhelst & Verhoeve 2007, Interspeech).  Three
// Lithuanian readers' sentence pauses are 0.2 to 0.6 of their length at a
// fast rate and 1.1 to 1.4 at a slow one (Kazlauskienė, Raškinis &
// Kalašinskaitė-Zavišienė 2025, Baltic Journal of Modern Computing 13).
// The square root is a gentle curve between the fixed pause there was and
// one that shrinks as fast as the words.  The floor is there because silent
// pauses at salient points bring the recall of time-compressed speech back
// to that of a normal rate (O'Leary et al. 2023, Trends in Hearing 27): a
// pause must never vanish.  0.5 is reached at four times the rate, 1.6 just
// under 0.4 of it.
double clausePauseRateFactor(double rate) {
  if (!(rate > 0.0) || !std::isfinite(rate)) return 1.0;
  return std::clamp(1.0 / std::sqrt(rate), 0.5, 1.6);
}

}  // namespace nvsp_frontend

#include "ReadwiseCatalogMatch.h"

#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace readwise {
namespace {

bool isAsciiSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool startsWithCaseInsensitive(const std::string_view s, const std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    if (a != prefix[i]) return false;
  }
  return true;
}

int compareCaseInsensitive(const std::string_view a, const std::string_view b) {
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb) return ca < cb ? -1 : 1;
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return 0;
}

std::string_view stripLeadingArticle(std::string_view title) {
  while (!title.empty() && (isAsciiSpace(title.front()) || title.front() == '"' || title.front() == '\'')) {
    title.remove_prefix(1);
  }
  for (const std::string_view art : {std::string_view("the "), std::string_view("an "), std::string_view("a ")}) {
    if (startsWithCaseInsensitive(title, art)) {
      std::string_view rest = title.substr(art.size());
      while (!rest.empty() && isAsciiSpace(rest.front())) rest.remove_prefix(1);
      if (!rest.empty()) return rest;
    }
  }
  return title;
}

bool isWordByte(const unsigned char c) { return c >= 0x80 || std::isalnum(c) != 0; }

// Matches 3-byte UTF-8 en-dash (E2 80 93), em-dash (E2 80 94), and
// curly single/double quotes (E2 80 98..99, 9C..9D).
bool isUtf8Punct3(const std::string_view s, const size_t i) {
  if (i + 2 >= s.size()) return false;
  const unsigned char b0 = static_cast<unsigned char>(s[i]);
  const unsigned char b1 = static_cast<unsigned char>(s[i + 1]);
  const unsigned char b2 = static_cast<unsigned char>(s[i + 2]);
  return b0 == 0xE2 && b1 == 0x80 &&
         (b2 == 0x93 || b2 == 0x94 || b2 == 0x98 || b2 == 0x99 || b2 == 0x9C || b2 == 0x9D);
}

std::string_view trimAsciiSpace(std::string_view s) {
  while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && isAsciiSpace(s.back())) s.remove_suffix(1);
  return s;
}

size_t countWordBytes(const std::string_view s) {
  size_t count = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if (isUtf8Punct3(s, i)) {
      i += 2;
      continue;
    }
    if (isWordByte(static_cast<unsigned char>(s[i]))) ++count;
  }
  return count;
}

size_t cleanTitle(const std::string_view input, char* out, const size_t cap) {
  if (cap == 0) return 0;
  std::string_view s = trimAsciiSpace(input);
  if (s.size() >= 7 && compareCaseInsensitive(s.substr(s.size() - 5), ".epub") == 0) {
    const std::string_view stripped = trimAsciiSpace(s.substr(0, s.size() - 5));
    if (stripped.size() >= 2) s = stripped;
  }
  while (!s.empty() && (s.back() == ')' || s.back() == ']')) {
    const char close = s.back();
    const char open = (close == ')') ? '(' : '[';
    int depth = 0;
    size_t matchPos = std::string_view::npos;
    for (size_t i = s.size(); i-- > 0;) {
      if (s[i] == close) {
        ++depth;
      } else if (s[i] == open) {
        --depth;
        if (depth == 0) {
          matchPos = i;
          break;
        }
      }
    }
    if (matchPos == std::string_view::npos) break;
    const std::string_view prefix = trimAsciiSpace(s.substr(0, matchPos));
    if (countWordBytes(prefix) < 2) break;
    s = prefix;
  }
  size_t n = std::min(s.size(), cap - 1);
  if (n < s.size()) {
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
  }
  if (n > 0) memcpy(out, s.data(), n);
  out[n] = '\0';
  return n;
}

size_t normalizeMatchBuf(std::string_view input, char* out, const size_t cap, const bool stripArticle) {
  if (cap == 0) return 0;
  if (stripArticle) input = stripLeadingArticle(input);
  size_t outLen = 0;
  for (size_t i = 0; i < input.size() && outLen + 1 < cap; ++i) {
    if (isUtf8Punct3(input, i)) {
      i += 2;
      continue;
    }
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c < 0x80) {
      if (std::isalnum(c)) {
        out[outLen++] = static_cast<char>(std::tolower(c));
      }
    } else {
      size_t seqLen = 1;
      if ((c & 0xE0) == 0xC0) {
        seqLen = 2;
      } else if ((c & 0xF0) == 0xE0) {
        seqLen = 3;
      } else if ((c & 0xF8) == 0xF0) {
        seqLen = 4;
      }
      if (i + seqLen > input.size()) seqLen = input.size() - i;
      if (outLen + seqLen >= cap) break;
      for (size_t k = 0; k < seqLen; ++k) {
        out[outLen++] = input[i + k];
      }
      i += seqLen - 1;
    }
  }
  out[outLen] = '\0';
  return outLen;
}

void splitSubtitle(const std::string_view input, std::string_view& mainPart, std::string_view& subPart) {
  size_t pos = 0;
  while (pos < input.size()) {
    size_t bestPos = std::string_view::npos;
    size_t bestLen = 0;
    auto consider = [&](const std::string_view delim) {
      const size_t found = input.find(delim, pos);
      if (found != std::string_view::npos && found < bestPos) {
        bestPos = found;
        bestLen = delim.size();
      }
    };
    consider(":");
    consider(" - ");
    consider("\xE2\x80\x94");
    consider("\xE2\x80\x93");
    if (bestPos == std::string_view::npos) break;
    const std::string_view prefix = trimAsciiSpace(input.substr(0, bestPos));
    if (countWordBytes(prefix) >= 2) {
      mainPart = prefix;
      subPart = trimAsciiSpace(input.substr(bestPos + bestLen));
      return;
    }
    pos = bestPos + bestLen;
  }
  mainPart = trimAsciiSpace(input);
  subPart = std::string_view();
}

int scoreTitleMatch(const std::string_view cloudTitle, const std::string_view apiTitle, BookMatchScratch& s) {
  const std::string_view svA(s.cleanA, cleanTitle(cloudTitle, s.cleanA, sizeof(s.cleanA)));
  const std::string_view svB(s.cleanB, cleanTitle(apiTitle, s.cleanB, sizeof(s.cleanB)));

  const size_t normLenA = normalizeMatchBuf(svA, s.bufA, sizeof(s.bufA), false);
  const size_t normLenB = normalizeMatchBuf(svB, s.bufB, sizeof(s.bufB), false);
  if (normLenA == 0 || normLenB == 0) return 0;
  if (normLenA == normLenB && memcmp(s.bufA, s.bufB, normLenA) == 0) return 4;

  const size_t artLenA = normalizeMatchBuf(svA, s.bufA, sizeof(s.bufA), true);
  const size_t artLenB = normalizeMatchBuf(svB, s.bufB, sizeof(s.bufB), true);
  if (artLenA > 0 && artLenA == artLenB && memcmp(s.bufA, s.bufB, artLenA) == 0) return 3;

  std::string_view mainA, subA, mainB, subB;
  splitSubtitle(svA, mainA, subA);
  splitSubtitle(svB, mainB, subB);
  const size_t baseLenA = normalizeMatchBuf(mainA, s.bufA, sizeof(s.bufA), true);
  const size_t baseLenB = normalizeMatchBuf(mainB, s.bufB, sizeof(s.bufB), true);
  if (baseLenA >= 3 && baseLenA == baseLenB && memcmp(s.bufA, s.bufB, baseLenA) == 0) {
    if (!subA.empty() && !subB.empty()) {
      const size_t subLenA = normalizeMatchBuf(subA, s.bufA, sizeof(s.bufA), false);
      const size_t subLenB = normalizeMatchBuf(subB, s.bufB, sizeof(s.bufB), false);
      if (subLenA > 0 && subLenB > 0 && (subLenA != subLenB || memcmp(s.bufA, s.bufB, subLenA) != 0)) {
        return 0;
      }
    }
    return 2;
  }
  return 0;
}

bool isAuthorStopword(const std::string_view tok) {
  static constexpr std::string_view kStopwords[] = {
      "and", "by", "with", "et", "al", "ed", "eds", "translated", "translator", "foreword", "introduction", "unknown",
  };
  for (const auto sw : kStopwords) {
    if (tok == sw) return true;
  }
  return false;
}

size_t tokenizeAuthor(const std::string_view input, char* buf, const size_t cap, BookMatchScratch::AuthorToken* all,
                      const size_t maxAll, BookMatchScratch::AuthorToken* outTokens, const size_t maxTokens) {
  size_t allCount = 0;
  size_t bufLen = 0;
  size_t primaryCount = 0;
  size_t i = 0;

  while (i < input.size() && allCount < maxAll && bufLen + 1 < cap) {
    if (isUtf8Punct3(input, i)) {
      i += 3;
      continue;
    }
    const unsigned char c0 = static_cast<unsigned char>(input[i]);
    if (!isWordByte(c0)) {
      ++i;
      continue;
    }
    const uint8_t start = static_cast<uint8_t>(bufLen);
    while (i < input.size() && bufLen + 1 < cap) {
      if (isUtf8Punct3(input, i)) break;
      const unsigned char c = static_cast<unsigned char>(input[i]);
      if (c < 0x80) {
        if (!std::isalnum(c)) break;
        buf[bufLen++] = static_cast<char>(std::tolower(c));
        ++i;
      } else {
        size_t seqLen = 1;
        if ((c & 0xE0) == 0xC0) {
          seqLen = 2;
        } else if ((c & 0xF0) == 0xE0) {
          seqLen = 3;
        } else if ((c & 0xF8) == 0xF0) {
          seqLen = 4;
        }
        if (i + seqLen > input.size()) seqLen = input.size() - i;
        if (bufLen + seqLen >= cap) break;
        for (size_t k = 0; k < seqLen; ++k) buf[bufLen++] = input[i + k];
        i += seqLen;
      }
    }
    const size_t len = bufLen - start;
    if (len == 0) break;
    const std::string_view tok(buf + start, len);
    if (!isAuthorStopword(tok)) {
      all[allCount++] = {start, static_cast<uint8_t>(len)};
      if (len > 1) ++primaryCount;
    } else {
      bufLen = start;
    }
  }

  size_t outCount = 0;
  const bool usePrimaryOnly = primaryCount > 0;
  for (size_t k = 0; k < allCount && outCount < maxTokens; ++k) {
    if (usePrimaryOnly && all[k].len == 1) continue;
    outTokens[outCount++] = all[k];
  }
  return outCount;
}

bool tokensSubset(const char* bufA, const BookMatchScratch::AuthorToken* tokA, const size_t countA, const char* bufB,
                  const BookMatchScratch::AuthorToken* tokB, const size_t countB) {
  for (size_t ia = 0; ia < countA; ++ia) {
    const std::string_view a(bufA + tokA[ia].off, tokA[ia].len);
    bool found = false;
    for (size_t ib = 0; ib < countB; ++ib) {
      const std::string_view b(bufB + tokB[ib].off, tokB[ib].len);
      if (a == b) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

int scoreAuthorMatch(const std::string_view cloudAuthor, const std::string_view apiAuthor, BookMatchScratch& s) {
  const size_t countA = tokenizeAuthor(cloudAuthor, s.bufA, sizeof(s.bufA), s.allTokens,
                                       sizeof(s.allTokens) / sizeof(s.allTokens[0]), s.tokA,
                                       sizeof(s.tokA) / sizeof(s.tokA[0]));
  const size_t countB = tokenizeAuthor(apiAuthor, s.bufB, sizeof(s.bufB), s.allTokens,
                                       sizeof(s.allTokens) / sizeof(s.allTokens[0]), s.tokB,
                                       sizeof(s.tokB) / sizeof(s.tokB[0]));
  if (countA == 0 || countB == 0) return 1;
  const bool aInB = tokensSubset(s.bufA, s.tokA, countA, s.bufB, s.tokB, countB);
  const bool bInA = tokensSubset(s.bufB, s.tokB, countB, s.bufA, s.tokA, countA);
  if (aInB && bInA) return 3;
  if (aInB || bInA) return 2;
  return 0;
}

}  // namespace

int scoreBookMatch(const std::string_view cloudTitle, const std::string_view cloudAuthor,
                   const std::string_view apiTitle, const std::string_view apiAuthor, BookMatchScratch& scratch) {
  const int titleTier = scoreTitleMatch(cloudTitle, apiTitle, scratch);
  if (titleTier == 0) return 0;
  const int authorTier = scoreAuthorMatch(cloudAuthor, apiAuthor, scratch);
  return authorTier == 0 ? 0 : (titleTier * 10 + authorTier);
}

int scoreBookMatch(const std::string_view cloudTitle, const std::string_view cloudAuthor,
                   const std::string_view apiTitle, const std::string_view apiAuthor) {
  auto scratch = makeUniqueNoThrow<BookMatchScratch>();
  if (!scratch) return 0;
  return scoreBookMatch(cloudTitle, cloudAuthor, apiTitle, apiAuthor, *scratch);
}

uint8_t scoreBooksV1Entry(const std::string_view cloudTitle, const std::string_view cloudAuthor,
                          const int64_t hintBookId, const BooksV1Candidate& candidate, BookMatchScratch& scratch) {
  if (hintBookId > 0 && hintBookId == candidate.bookId) return EXACT_BOOK_ID_MATCH_SCORE;
  int best = scoreBookMatch(cloudTitle, cloudAuthor, candidate.title, candidate.author, scratch);
  if (!candidate.productTitle.empty()) {
    best = std::max(best, scoreBookMatch(cloudTitle, cloudAuthor, candidate.productTitle, candidate.productAuthor,
                                         scratch));
    if (candidate.productAuthor.empty() && !candidate.author.empty()) {
      best = std::max(best, scoreBookMatch(cloudTitle, cloudAuthor, candidate.productTitle, candidate.author, scratch));
    }
  }
  if (candidate.author.empty() && !candidate.productAuthor.empty() && !candidate.title.empty()) {
    best = std::max(best, scoreBookMatch(cloudTitle, cloudAuthor, candidate.title, candidate.productAuthor, scratch));
  }
  if (best <= 0) return 0;
  return static_cast<uint8_t>(best * 4 + (candidate.isEbookOrigin ? 2 : 0) + (hintBookId <= 0 ? 1 : 0));
}

}  // namespace readwise

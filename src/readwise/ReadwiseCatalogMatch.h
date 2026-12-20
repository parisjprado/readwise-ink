#pragma once

#include <cstdint>
#include <string_view>

namespace readwise {

constexpr uint8_t EXACT_BOOK_ID_MATCH_SCORE = 200;

// Reusable scratch buffers (720 B) kept off ESP32-C3's 8 KB loopTask stack during
// repeated Cloud catalog matching.
struct BookMatchScratch {
  struct AuthorToken {
    uint8_t off;
    uint8_t len;
  };
  char cleanA[160];
  char cleanB[160];
  char bufA[160];
  char bufB[160];
  AuthorToken allTokens[16];
  AuthorToken tokA[12];
  AuthorToken tokB[12];
};

struct BooksV1Candidate {
  int64_t bookId = 0;
  std::string_view title;
  std::string_view author;
  std::string_view productTitle;
  std::string_view productAuthor;
  bool isEbookOrigin = false;
};

// Scores how well a Reader EPUB (cloudTitle/cloudAuthor) matches a Readwise Books
// entry (apiTitle/apiAuthor). Returns 0 for no match, or 21..43 (higher is stronger).
int scoreBookMatch(std::string_view cloudTitle, std::string_view cloudAuthor, std::string_view apiTitle,
                   std::string_view apiAuthor, BookMatchScratch& scratch);

// Convenience overload allocating a temporary BookMatchScratch via makeUniqueNoThrow.
int scoreBookMatch(std::string_view cloudTitle, std::string_view cloudAuthor, std::string_view apiTitle,
                   std::string_view apiAuthor);

// Scores a Reader CloudBook against a Readwise Books v1 record (book + product fields).
// Returns EXACT_BOOK_ID_MATCH_SCORE (200) on cached/sidecar bookId match, 0 on mismatch,
// or 84..175 with tie-breaks favoring ebook creation origins and unlinked Reader entries.
uint8_t scoreBooksV1Entry(std::string_view cloudTitle, std::string_view cloudAuthor, int64_t hintBookId,
                          const BooksV1Candidate& candidate, BookMatchScratch& scratch);

}  // namespace readwise

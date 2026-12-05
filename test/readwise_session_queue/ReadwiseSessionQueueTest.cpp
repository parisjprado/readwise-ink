#include <HalStorage.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "readwise/ReadwiseSessionQueue.h"

namespace {

readwise::CloudBook makeCloudBook(const char* id, const char* title, const float progress,
                                  const readwise::ReadingShelf shelf = readwise::ReadingShelf::Unknown) {
  readwise::CloudBook book;
  book.readerDocId = id;
  book.title = title;
  book.author = "Author";
  book.readingProgress = progress;
  book.shelf = shelf;
  return book;
}

void clearPendingState() {
  Storage.clear();
  Storage.mkdir("/.crosspoint");
}

}  // namespace

TEST(ReadwiseSessionQueueTest, SortCloudBooksPlacesCurrentlyReadingAlphabeticallyBeforeLibrary) {
  std::vector<readwise::CloudBook> books = {
      makeCloudBook("l_verity", "Verity", 1.0f),
      makeCloudBook("c_mockingbird", "To Kill a Mockingbird", 0.30f, readwise::ReadingShelf::CurrentlyReading),
      makeCloudBook("l_tapeworm", "Tapeworm", 0.0f),
      makeCloudBook("l_unkown", "The Unkown", 0.0f),
      makeCloudBook("l_mtrain", "The Midnight Train", 1.0f),
      makeCloudBook("l_amittyville", "The Amittyville Horro", 0.0f),
      makeCloudBook("l_deep", "Deep Work", 1.0f),
      makeCloudBook("c_tender", "Tender is the Flesh", 0.15f, readwise::ReadingShelf::CurrentlyReading),
      makeCloudBook("l_mlibrary", "The Midnight Library", 0.0f),
      makeCloudBook("l_gillespie", "The Haunting of Gillespie House", 0.45f, readwise::ReadingShelf::Library),
      makeCloudBook("l_ashburn", "The Haunting of Ashburn House", 0.0f),
  };

  readwise::sortCloudBooks(books);

  ASSERT_EQ(books.size(), 11u);
  // Top section: Currently Reading (alphabetical)
  EXPECT_EQ(books[0].title, "Tender is the Flesh");
  EXPECT_EQ(books[1].title, "To Kill a Mockingbird");
  // Bottom section: Library (Want to Read, Finished, Did Not Finish interleaved alphabetically, ignoring leading "The ")
  EXPECT_EQ(books[2].title, "The Amittyville Horro");
  EXPECT_EQ(books[3].title, "Deep Work");
  EXPECT_EQ(books[4].title, "The Haunting of Ashburn House");
  EXPECT_EQ(books[5].title, "The Haunting of Gillespie House");
  EXPECT_EQ(books[6].title, "The Midnight Library");
  EXPECT_EQ(books[7].title, "The Midnight Train");
  EXPECT_EQ(books[8].title, "Tapeworm");
  EXPECT_EQ(books[9].title, "The Unkown");
  EXPECT_EQ(books[10].title, "Verity");
}

TEST(ReadwiseSessionQueueTest, SortCloudBooksStripsArticlesAndRespectsExplicitShelf) {
  const auto shelfCur0 = makeCloudBook("cur0", "the zebra", 0.0f, readwise::ReadingShelf::CurrentlyReading);
  const auto shelfLib50 = makeCloudBook("lib50", "An American Tragedy", 0.50f, readwise::ReadingShelf::Library);
  EXPECT_TRUE(readwise::isCurrentlyReading(shelfCur0));
  EXPECT_FALSE(readwise::isCurrentlyReading(shelfLib50));
  EXPECT_TRUE(readwise::isCurrentlyReading(makeCloudBook("unk_mid", "Mid", 0.25f)));
  EXPECT_FALSE(readwise::isCurrentlyReading(makeCloudBook("unk_tiny", "Tiny", 0.005f)));
  EXPECT_FALSE(readwise::isCurrentlyReading(makeCloudBook("unk_done", "Done", 0.996f)));

  std::vector<readwise::CloudBook> books = {
      makeCloudBook("z", "the zebra", 0.0f),
      makeCloudBook("the_word", "The", 0.0f),
      makeCloudBook("tale", "A Tale of Two Cities", 0.0f),
      makeCloudBook("apple", "Apple", 0.0f),
      makeCloudBook("an_word", "An", 0.0f),
      shelfLib50,
      makeCloudBook("a_word", "A", 0.0f),
      shelfCur0,
  };

  readwise::sortCloudBooks(books);

  ASSERT_EQ(books.size(), 8u);
  EXPECT_EQ(books[0].readerDocId, "cur0");
  EXPECT_EQ(books[1].title, "A");
  EXPECT_EQ(books[2].title, "An American Tragedy");
  EXPECT_EQ(books[3].title, "An");
  EXPECT_EQ(books[4].title, "Apple");
  EXPECT_EQ(books[5].title, "A Tale of Two Cities");
  EXPECT_EQ(books[6].title, "The");
  EXPECT_EQ(books[7].title, "the zebra");
}

TEST(ReadwiseSessionQueueTest, SortCloudBooksSatisfiesStrictWeakOrderingOnArticleTies) {
  const std::vector<readwise::CloudBook> base = {
      makeCloudBook("01", "The Alpha", 0.20f),
      makeCloudBook("02", "alpha", 0.80f),
      makeCloudBook("03", "A Beta", 0.50f),
  };
  std::vector<size_t> perm = {0, 1, 2};
  do {
    std::vector<readwise::CloudBook> books;
    for (const size_t idx : perm) books.push_back(base[idx]);
    readwise::sortCloudBooks(books);
    ASSERT_EQ(books.size(), 3u);
    EXPECT_EQ(books[0].readerDocId, "02");
    EXPECT_EQ(books[1].readerDocId, "01");
    EXPECT_EQ(books[2].readerDocId, "03");
  } while (std::next_permutation(perm.begin(), perm.end()));
}

TEST(ReadwiseSessionQueueTest, CloudLibraryCachePersistsReadingShelf) {
  clearPendingState();
  const std::vector<readwise::CloudBook> input = {
      makeCloudBook("c1", "Currently Reading Zero Progress", 0.0f, readwise::ReadingShelf::CurrentlyReading),
      makeCloudBook("l1", "DNF Halfway Book", 0.45f, readwise::ReadingShelf::Library),
      makeCloudBook("u1", "Legacy Progress Fallback", 0.35f, readwise::ReadingShelf::Unknown),
  };
  ASSERT_TRUE(readwise::saveCloudLibraryCache(input));

  std::vector<readwise::CloudBook> loaded;
  ASSERT_TRUE(readwise::loadCloudLibraryCache(loaded));
  ASSERT_EQ(loaded.size(), 3u);
  EXPECT_EQ(loaded[0].shelf, readwise::ReadingShelf::CurrentlyReading);
  EXPECT_TRUE(readwise::isCurrentlyReading(loaded[0]));
  EXPECT_EQ(loaded[1].shelf, readwise::ReadingShelf::Library);
  EXPECT_FALSE(readwise::isCurrentlyReading(loaded[1]));
  EXPECT_EQ(loaded[2].shelf, readwise::ReadingShelf::Unknown);
  EXPECT_TRUE(readwise::isCurrentlyReading(loaded[2]));
}

TEST(ReadwiseSessionQueueTest, PendingHighlightBooksLifecycleAndRename) {
  clearPendingState();
  EXPECT_FALSE(readwise::hasPendingHighlightBooks());

  EXPECT_TRUE(readwise::notePendingHighlightBook("/Books/One.epub"));
  EXPECT_TRUE(readwise::notePendingHighlightBook("/Books/One.epub"));  // dedup
  EXPECT_TRUE(readwise::notePendingHighlightBook("/Books/Two.epub"));
  EXPECT_TRUE(readwise::hasPendingHighlightBooks());

  std::vector<std::string> loaded;
  EXPECT_TRUE(readwise::loadPendingHighlightBooks(loaded));
  ASSERT_EQ(loaded.size(), 2u);
  EXPECT_EQ(loaded[0], "/Books/One.epub");
  EXPECT_EQ(loaded[1], "/Books/Two.epub");

  // Renaming updates path without creating duplicates.
  readwise::renamePendingHighlightBook("/Books/One.epub", "/Books/Read/One.epub");
  loaded.clear();
  EXPECT_TRUE(readwise::loadPendingHighlightBooks(loaded));
  ASSERT_EQ(loaded.size(), 2u);
  EXPECT_EQ(loaded[0], "/Books/Read/One.epub");
  EXPECT_EQ(loaded[1], "/Books/Two.epub");

  // Renaming onto an already queued path removes duplicate entry.
  readwise::renamePendingHighlightBook("/Books/Read/One.epub", "/Books/Two.epub");
  loaded.clear();
  EXPECT_TRUE(readwise::loadPendingHighlightBooks(loaded));
  ASSERT_EQ(loaded.size(), 1u);
  EXPECT_EQ(loaded[0], "/Books/Two.epub");

  // Removing the last book clears pending state cleanly.
  EXPECT_TRUE(readwise::removePendingHighlightBooks({"/Books/Two.epub"}));
  EXPECT_FALSE(readwise::hasPendingHighlightBooks());
}

TEST(ReadwiseSessionQueueTest, PendingHighlightBooksSupportsFull64Cap) {
  clearPendingState();
  for (int i = 0; i < 64; ++i) {
    char path[48];
    snprintf(path, sizeof(path), "/Books/Book_%02d.epub", i);
    EXPECT_TRUE(readwise::notePendingHighlightBook(path));
  }
  EXPECT_FALSE(readwise::notePendingHighlightBook("/Books/Book_64.epub"));

  std::vector<std::string> loaded;
  EXPECT_TRUE(readwise::loadPendingHighlightBooks(loaded));
  EXPECT_EQ(loaded.size(), 64u);
}

#include <HalStorage.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "readwise/ReadwiseCatalogMatch.h"
#include "readwise/ReadwiseProgressPolicy.h"
#include "readwise/ReadwiseReaderListParser.h"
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
  const auto shelfCurDone = makeCloudBook("cur1", "Done But Still Here", 1.0f, readwise::ReadingShelf::CurrentlyReading);
  const auto shelfLib50 = makeCloudBook("lib50", "An American Tragedy", 0.50f, readwise::ReadingShelf::Library);
  EXPECT_TRUE(readwise::isCurrentlyReading(shelfCur0));
  EXPECT_TRUE(readwise::isCurrentlyReading(shelfCurDone));
  EXPECT_FALSE(readwise::isCurrentlyReading(shelfLib50));
  EXPECT_FALSE(readwise::isCurrentlyReading(makeCloudBook("unk_mid", "Mid", 0.25f, readwise::ReadingShelf::Unknown)));
  EXPECT_FALSE(readwise::isCurrentlyReading(makeCloudBook("unk_half", "Half", 0.50f, readwise::ReadingShelf::Unknown)));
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
  auto drmBook = makeCloudBook("drm1", "Purchased Bookstore EPUB", 0.10f, readwise::ReadingShelf::CurrentlyReading);
  drmBook.drmProtected = true;
  auto clearedDrm = makeCloudBook("loc1", "Downloaded Clears DRM Flag", 0.20f, readwise::ReadingShelf::Library);
  clearedDrm.localPath = "/Readwise/Downloaded.epub";
  clearedDrm.drmProtected = true;
  Storage.mkdir("/Readwise");
  fake::add("/Readwise/Downloaded.epub", "epub");

  const std::vector<readwise::CloudBook> input = {
      makeCloudBook("c1", "Currently Reading Zero Progress", 0.0f, readwise::ReadingShelf::CurrentlyReading),
      makeCloudBook("l1", "DNF Halfway Book", 0.45f, readwise::ReadingShelf::Library),
      makeCloudBook("u1", "Unknown Mid Progress Must Stay Library", 0.35f, readwise::ReadingShelf::Unknown),
      drmBook,
      clearedDrm,
  };
  ASSERT_TRUE(readwise::saveCloudLibraryCache(input));

  std::vector<readwise::CloudBook> loaded;
  ASSERT_TRUE(readwise::loadCloudLibraryCache(loaded));
  ASSERT_EQ(loaded.size(), 5u);
  EXPECT_EQ(loaded[0].shelf, readwise::ReadingShelf::CurrentlyReading);
  EXPECT_TRUE(readwise::isCurrentlyReading(loaded[0]));
  EXPECT_FALSE(loaded[0].drmProtected);
  EXPECT_EQ(loaded[1].shelf, readwise::ReadingShelf::Library);
  EXPECT_FALSE(readwise::isCurrentlyReading(loaded[1]));
  EXPECT_EQ(loaded[2].shelf, readwise::ReadingShelf::Unknown);
  EXPECT_FALSE(readwise::isCurrentlyReading(loaded[2]));
  EXPECT_TRUE(loaded[3].drmProtected);
  EXPECT_FALSE(loaded[4].drmProtected);
}

TEST(ReadwiseSessionQueueTest, CloudLibraryCacheInvalidatesLegacyV1Entries) {
  clearPendingState();
  fake::add("/.crosspoint/readwise_library.json",
            "{\"doc_id\":\"old1\",\"book_id\":42,\"title\":\"Old V1\",\"author\":\"Auth\","
            "\"progress\":0.5,\"words\":1000,\"local_path\":\"\",\"shelf\":1}\n"
            "{\"v\":2,\"doc_id\":\"old2\",\"book_id\":43,\"title\":\"Old V2\",\"author\":\"Auth\","
            "\"progress\":0.5,\"words\":1000,\"local_path\":\"\",\"shelf\":1}\n");

  std::vector<readwise::CloudBook> loaded;
  EXPECT_FALSE(readwise::loadCloudLibraryCache(loaded));
  EXPECT_TRUE(loaded.empty());
}

TEST(ReadwiseSessionQueueTest, ScoreBookMatchHandlesCatalogDiscrepancies) {
  // Exact normalized title + author scores highest (43)
  EXPECT_EQ(readwise::scoreBookMatch("Middlemarch", "George Eliot", "Middlemarch", "George Eliot"), 43);
  // Stripped .epub and edition parentheticals still score full title tier
  EXPECT_EQ(readwise::scoreBookMatch("Middlemarch (50th Anniversary Edition).epub", "George Eliot", "Middlemarch",
                                     "George Eliot"),
            43);
  // Leading article difference matches on title tier 3
  EXPECT_EQ(readwise::scoreBookMatch("The Midnight Library", "Matt Haig", "Midnight Library", "Matt Haig"), 33);
  // Subtitle difference matches when only one side has subtitle or subtitles agree
  EXPECT_EQ(readwise::scoreBookMatch("Deep Work", "Cal Newport",
                                     "Deep Work: Rules for Focused Success in a Distracted World", "Cal Newport"),
            23);
  // Conflicting subtitles must NOT match
  EXPECT_EQ(readwise::scoreBookMatch("Dune: Book 1", "Frank Herbert", "Dune: Book 2", "Frank Herbert"), 0);
  // Author reordering "Last, First" matches as exact token set
  EXPECT_EQ(readwise::scoreBookMatch("Tender Is the Flesh", "Agustina Bazterrica", "Tender Is the Flesh",
                                     "Bazterrica, Agustina"),
            43);
  // Co-author / translator subset matches
  EXPECT_EQ(readwise::scoreBookMatch("Tender Is the Flesh", "Agustina Bazterrica", "Tender Is the Flesh",
                                     "Agustina Bazterrica, Sarah Moses (Translator)"),
            42);
  // Initials vs full given names matches on surname subset
  EXPECT_EQ(readwise::scoreBookMatch("Harry Potter", "J. K. Rowling", "Harry Potter", "Joanne Rowling"), 42);
  // Missing or "Unknown" author still matches by title (weaker tier)
  EXPECT_EQ(readwise::scoreBookMatch("Verity", "", "Verity", "Colleen Hoover"), 41);
  EXPECT_EQ(readwise::scoreBookMatch("Verity", "Unknown", "Verity", "Colleen Hoover"), 41);
  // Conflicting non-empty authors must NOT match
  EXPECT_EQ(readwise::scoreBookMatch("Verity", "Colleen Hoover", "Verity", "Someone Else"), 0);
}

TEST(ReadwiseSessionQueueTest, ScoreBooksV1EntryPrioritizesHintBookIdProductAndEbookOrigin) {
  readwise::BookMatchScratch scratch;

  // Exact cached/sidecar bookId match wins even when titles differ.
  readwise::BooksV1Candidate exactId{777, "Completely Renamed Title", "Someone", "", "", false};
  EXPECT_EQ(readwise::scoreBooksV1Entry("Uploaded Filename", "Author", 777, exactId, scratch),
            readwise::EXACT_BOOK_ID_MATCH_SCORE);

  // Catalog product title/author fallback matches when top-level title/author differ or are empty.
  readwise::BooksV1Candidate prodFallback{101, "My Uploaded File", "", "Middlemarch", "George Eliot", true};
  EXPECT_GT(readwise::scoreBooksV1Entry("Middlemarch", "George Eliot", 0, prodFallback, scratch), 0u);

  readwise::BooksV1Candidate mixedAuthor{102, "Middlemarch", "", "Paperback Edition", "George Eliot", false};
  EXPECT_GT(readwise::scoreBooksV1Entry("Middlemarch", "George Eliot", 0, mixedAuthor, scratch), 0u);

  // uploaded_ebook/bookstore_ebook beats non-ebook creation_origin on equal title/author match.
  readwise::BooksV1Candidate goodreadsCand{201, "Deep Work", "Cal Newport", "", "", false};
  readwise::BooksV1Candidate ebookCand{202, "Deep Work", "Cal Newport", "", "", true};
  EXPECT_GT(readwise::scoreBooksV1Entry("Deep Work", "Cal Newport", 0, ebookCand, scratch),
            readwise::scoreBooksV1Entry("Deep Work", "Cal Newport", 0, goodreadsCand, scratch));

  // Unlinked Reader entry (hintBookId == 0) is preferred over stealing a different hintBookId.
  EXPECT_GT(readwise::scoreBooksV1Entry("Deep Work", "Cal Newport", 0, ebookCand, scratch),
            readwise::scoreBooksV1Entry("Deep Work", "Cal Newport", 999, ebookCand, scratch));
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

using readwise::decideProgress;
using readwise::ProgressAction;

TEST(ReadwiseSessionQueueTest, DecideProgressPullsWhenOnlyReadwiseMoved) {
  // Synced at 30% on both sides, then the phone read to 60% and this device stayed put.
  EXPECT_EQ(decideProgress(0.30f, 0.60f, 0.30f, 0.30f), ProgressAction::Pull);
}

TEST(ReadwiseSessionQueueTest, DecideProgressPushesWhenOnlyThisDeviceMoved) {
  EXPECT_EQ(decideProgress(0.45f, 0.30f, 0.30f, 0.30f), ProgressAction::Push);
  // A deliberate rewind on this device counts: Readwise did not change since the last sync.
  EXPECT_EQ(decideProgress(0.10f, 0.60f, 0.60f, 0.60f), ProgressAction::Push);
}

TEST(ReadwiseSessionQueueTest, DecideProgressFurtherAheadWinsWhenBothMoved) {
  EXPECT_EQ(decideProgress(0.31f, 0.60f, 0.30f, 0.30f), ProgressAction::Pull);
  EXPECT_EQ(decideProgress(0.70f, 0.60f, 0.30f, 0.30f), ProgressAction::Push);
}

TEST(ReadwiseSessionQueueTest, DecideProgressWithoutHistoryFurtherAheadWins) {
  EXPECT_EQ(decideProgress(0.20f, 0.60f, -1.0f, -1.0f), ProgressAction::Pull);
  EXPECT_EQ(decideProgress(0.80f, 0.60f, -1.0f, -1.0f), ProgressAction::Push);
}

TEST(ReadwiseSessionQueueTest, DecideProgressTreatsNearbyPositionsAsInSync) {
  EXPECT_EQ(decideProgress(0.300f, 0.302f, -1.0f, -1.0f), ProgressAction::InSync);
  EXPECT_EQ(decideProgress(0.30f, 0.30f, 0.10f, 0.10f), ProgressAction::InSync);
}

TEST(ReadwiseSessionQueueTest, DecideProgressDoesNotRollBackAfterPullLandsAtChapterStart) {
  // Pulled 60%, landed at the 58% chapter start. Nothing read since: stay put, push nothing.
  EXPECT_EQ(decideProgress(0.58f, 0.60f, 0.58f, 0.60f), ProgressAction::InSync);
  // Read a bit on this device afterwards: it is now authoritative, even though it is behind 60%.
  EXPECT_EQ(decideProgress(0.585f, 0.60f, 0.58f, 0.60f), ProgressAction::Push);
}

TEST(ReadwiseSessionQueueTest, DecideProgressHandlesMissingRemotePosition) {
  EXPECT_EQ(decideProgress(0.25f, -1.0f, -1.0f, -1.0f), ProgressAction::Push);
  EXPECT_EQ(decideProgress(0.25f, -1.0f, 0.25f, -1.0f), ProgressAction::InSync);
  EXPECT_EQ(decideProgress(0.0f, -1.0f, -1.0f, -1.0f), ProgressAction::InSync);
}

TEST(ReadwiseSessionQueueTest, DecideProgressWithPartialHistoryFurtherAheadWins) {
  // Sidecar written before syncedLocalProgress existed (syncedLocal < 0, syncedRemote >= 0):
  // Readwise holds 50%, this device stayed at 20% or 0% -> must Pull, not Push.
  EXPECT_EQ(decideProgress(0.20f, 0.50f, -1.0f, 0.50f), ProgressAction::Pull);
  EXPECT_EQ(decideProgress(0.0f, 0.50f, -1.0f, 0.50f), ProgressAction::Pull);
  EXPECT_EQ(decideProgress(0.80f, 0.50f, -1.0f, 0.50f), ProgressAction::Push);
  // Symmetric partial history (syncedRemote < 0, syncedLocal >= 0):
  EXPECT_EQ(decideProgress(0.20f, 0.50f, 0.20f, -1.0f), ProgressAction::Pull);
  EXPECT_EQ(decideProgress(0.80f, 0.50f, 0.80f, -1.0f), ProgressAction::Push);
}

TEST(ReadwiseSessionQueueTest, LocalProgressMovedSkipsUnreadBooks) {
  EXPECT_FALSE(readwise::localProgressMoved(0.0f, -1.0f));
  EXPECT_TRUE(readwise::localProgressMoved(0.0123f, -1.0f));
  EXPECT_FALSE(readwise::localProgressMoved(0.4210f, 0.4210f));
  EXPECT_TRUE(readwise::localProgressMoved(0.4220f, 0.4210f));
  EXPECT_TRUE(readwise::localProgressMoved(0.0f, 0.1f));
}

TEST(ReadwiseSessionQueueTest, BookSidecarPersistsSyncedLocalProgress) {
  clearPendingState();
  Storage.mkdir("/Books");
  readwise::BookSidecar sidecar;
  sidecar.bookId = 42;
  sidecar.remoteProgress = 0.6f;
  sidecar.syncedLocalProgress = 0.58f;
  ASSERT_TRUE(readwise::saveBookSidecar("/Books/Sample.epub", sidecar));

  readwise::BookSidecar loaded;
  ASSERT_TRUE(readwise::loadBookSidecar("/Books/Sample.epub", loaded));
  EXPECT_FLOAT_EQ(loaded.remoteProgress, 0.6f);
  EXPECT_FLOAT_EQ(loaded.syncedLocalProgress, 0.58f);

  // Sidecars written before this field existed read back as "unknown".
  readwise::BookSidecar legacy;
  legacy.bookId = 7;
  legacy.syncedLocalProgress = -1.0f;
  ASSERT_TRUE(readwise::saveBookSidecar("/Books/Legacy.epub", legacy));
  readwise::BookSidecar legacyLoaded;
  ASSERT_TRUE(readwise::loadBookSidecar("/Books/Legacy.epub", legacyLoaded));
  EXPECT_LT(legacyLoaded.syncedLocalProgress, 0.0f);
}

TEST(ReadwiseSessionQueueTest, DropPendingSessionsForBookRemovesMatchingAndZeroProgressOnly) {
  clearPendingState();

  readwise::QueuedSession pulledBookSession;
  pulledBookSession.bookPath = "/Books/Pulled.epub";
  pulledBookSession.bookId = 101;
  pulledBookSession.startProgressBp = 1000;
  pulledBookSession.endProgressBp = 1500;
  pulledBookSession.activeSeconds = 60;
  ASSERT_TRUE(readwise::enqueueSession(pulledBookSession));

  readwise::QueuedSession zeroProgressOtherBook;
  zeroProgressOtherBook.bookPath = "/Books/Zero.epub";
  zeroProgressOtherBook.bookId = 102;
  zeroProgressOtherBook.startProgressBp = 2500;
  zeroProgressOtherBook.endProgressBp = 2500;
  zeroProgressOtherBook.activeSeconds = 120;
  ASSERT_TRUE(readwise::enqueueSession(zeroProgressOtherBook));

  readwise::QueuedSession validOtherBook;
  validOtherBook.bookPath = "/Books/Other.epub";
  validOtherBook.bookId = 103;
  validOtherBook.startProgressBp = 3000;
  validOtherBook.endProgressBp = 4200;
  validOtherBook.activeSeconds = 90;
  ASSERT_TRUE(readwise::enqueueSession(validOtherBook));

  ASSERT_TRUE(readwise::dropPendingSessionsForBook("/Books/Pulled.epub"));

  std::vector<readwise::QueuedSession> remaining;
  ASSERT_TRUE(readwise::loadPendingSessions(remaining));
  ASSERT_EQ(remaining.size(), 1u);
  EXPECT_EQ(remaining[0].bookPath, "/Books/Other.epub");
  EXPECT_EQ(remaining[0].endProgressBp, 4200u);
}

TEST(ReadwiseSessionQueueTest, RenamePendingSessionBookUpdatesOnlyMatchingPath) {
  clearPendingState();

  readwise::QueuedSession move1;
  move1.bookPath = "/Books/MoveMe.epub";
  move1.bookId = 201;
  move1.startProgressBp = 1000;
  move1.endProgressBp = 2500;
  move1.activeSeconds = 40;
  ASSERT_TRUE(readwise::enqueueSession(move1));

  readwise::QueuedSession stay;
  stay.bookPath = "/Books/Stay.epub";
  stay.bookId = 202;
  stay.startProgressBp = 3000;
  stay.endProgressBp = 3500;
  stay.activeSeconds = 50;
  ASSERT_TRUE(readwise::enqueueSession(stay));

  readwise::QueuedSession move2 = move1;
  move2.startProgressBp = 2500;
  move2.endProgressBp = 10000;
  ASSERT_TRUE(readwise::enqueueSession(move2));

  readwise::renamePendingSessionBook("/Books/MoveMe.epub", "/read/MoveMe.epub");

  std::vector<readwise::QueuedSession> loaded;
  ASSERT_TRUE(readwise::loadPendingSessions(loaded));
  ASSERT_EQ(loaded.size(), 3u);
  EXPECT_EQ(loaded[0].bookPath, "/read/MoveMe.epub");
  EXPECT_EQ(loaded[1].bookPath, "/Books/Stay.epub");
  EXPECT_EQ(loaded[2].bookPath, "/read/MoveMe.epub");
}

TEST(ReadwiseSessionQueueTest, RecoverActiveSessionCheckpointIgnoresZeroProgressSession) {
  clearPendingState();

  readwise::QueuedSession cp;
  cp.bookPath = "/Books/UnreadLock.epub";
  cp.bookId = 200;
  cp.startProgressBp = 1200;
  cp.endProgressBp = 1200;
  cp.activeSeconds = 30;
  ASSERT_TRUE(readwise::saveActiveSessionCheckpoint(cp));

  EXPECT_FALSE(readwise::recoverActiveSessionCheckpoint());
  EXPECT_FALSE(readwise::hasPendingSessions());
}

TEST(ReadwiseSessionQueueTest, ReaderListParserDetectsDrmWithoutRetainingUrls) {
  std::vector<readwise::CloudBook> out;
  readwise::ReadwiseReaderListParser parser(out, 10);
  ASSERT_TRUE(parser.ready());

  const std::string longUrl = "https://s3.example.com/" + std::string(2200, 'x');
  const std::string json =
      std::string(R"({"nextPageCursor":"cur-2","meta":{"results":[{"id":"fake"}]},"results":[)") +
      R"({"id":"doc_null","title":"Null Url","author":"A","parent_id":null,"reading_progress":0.25,"word_count":1000,"raw_source_url":null},)" +
      R"({"id":"doc_empty","title":"Empty Url","author":"B","parent_id":null,"reading_progress":1.5,"word_count":2000,"raw_source_url":""},)" +
      R"({"id":"doc_short","title":"Short Url","author":"C","parent_id":null,"reading_progress":0.5,"word_count":3000,"raw_source_url":"https://s3.example.com/book.epub"},)" +
      R"({"id":"doc_long","title":"Long Url","author":"D","parent_id":null,"reading_progress":0.1,"word_count":4000,"raw_source_url":")" +
      longUrl + R"("},)" +
      R"({"id":"doc_child","title":"Child Note","author":"E","parent_id":"doc_short","raw_source_url":"https://s3.example.com/child.epub"},)" +
      R"({"id":"doc_nested","title":"Nested Tags","author":"F","parent_id":null,"tags":{"id":"tag_id","title":"tag_title","raw_source_url":"https://s3.example.com/tag.epub"},"notes":[{"id":"note_id","raw_source_url":"https://s3.example.com/note.epub"}],"raw_source_url":null})" +
      R"(]})";

  // Feed in small chunks to verify incremental SAX handling across boundaries.
  for (size_t off = 0; off < json.size(); off += 137) {
    const size_t n = std::min<size_t>(137, json.size() - off);
    ASSERT_TRUE(parser.feed(json.data() + off, n));
  }
  ASSERT_FALSE(parser.hasError());
  EXPECT_EQ(parser.nextPageCursor(), "cur-2");
  ASSERT_EQ(out.size(), 5u);

  EXPECT_EQ(out[0].readerDocId, "doc_null");
  EXPECT_TRUE(out[0].drmProtected);
  EXPECT_FLOAT_EQ(out[0].readingProgress, 0.25f);
  EXPECT_EQ(out[0].wordCount, 1000);

  EXPECT_EQ(out[1].readerDocId, "doc_empty");
  EXPECT_TRUE(out[1].drmProtected);
  EXPECT_FLOAT_EQ(out[1].readingProgress, 1.0f);

  EXPECT_EQ(out[2].readerDocId, "doc_short");
  EXPECT_FALSE(out[2].drmProtected);

  EXPECT_EQ(out[3].readerDocId, "doc_long");
  EXPECT_FALSE(out[3].drmProtected);

  EXPECT_EQ(out[4].readerDocId, "doc_nested");
  EXPECT_EQ(out[4].title, "Nested Tags");
  EXPECT_TRUE(out[4].drmProtected);
}

TEST(ReadwiseSessionQueueTest, ReaderListParserRespectsMaxBooksAndNumericParentId) {
  std::vector<readwise::CloudBook> out;
  readwise::ReadwiseReaderListParser parser(out, 1);
  ASSERT_TRUE(parser.ready());

  const std::string json =
      R"({"nextPageCursor":null,"results":[)"
      R"({"id":"child_num","title":"Child Num","parent_id":42,"raw_source_url":"https://s3.example.com/a"},)"
      R"({"id":"first","title":"First","raw_source_url":"https://s3.example.com/b"},)"
      R"({"id":"second","title":"Second","raw_source_url":null})"
      R"(]})";

  ASSERT_TRUE(parser.feed(json.data(), json.size()));
  EXPECT_TRUE(parser.nextPageCursor().empty());
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].readerDocId, "first");
  EXPECT_FALSE(out[0].drmProtected);
}

TEST(ReadwiseSessionQueueTest, ReaderListParserRejectsNonJsonAndTruncatedBodies) {
  {
    std::vector<readwise::CloudBook> out;
    readwise::ReadwiseReaderListParser parser(out, 10);
    ASSERT_TRUE(parser.ready());
    const std::string html = "<html><body>Captive portal</body></html>";
    parser.feed(html.data(), html.size());
    EXPECT_FALSE(parser.isComplete());
    EXPECT_TRUE(out.empty());
  }
  {
    std::vector<readwise::CloudBook> out;
    readwise::ReadwiseReaderListParser parser(out, 10);
    ASSERT_TRUE(parser.ready());
    const std::string truncated = R"({"results":[{"id":"a")";
    parser.feed(truncated.data(), truncated.size());
    EXPECT_FALSE(parser.isComplete());
  }
  {
    std::vector<readwise::CloudBook> out;
    readwise::ReadwiseReaderListParser parser(out, 10);
    ASSERT_TRUE(parser.ready());
    const std::string empty = R"({"results":[]})";
    ASSERT_TRUE(parser.feed(empty.data(), empty.size()));
    EXPECT_TRUE(parser.isComplete());
    EXPECT_TRUE(out.empty());
  }
}

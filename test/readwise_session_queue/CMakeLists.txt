add_executable(ReadwiseSessionQueueTest
  ReadwiseSessionQueueTest.cpp
  ${REPO_ROOT}/src/readwise/ReadwiseSessionQueue.cpp
)
target_include_directories(ReadwiseSessionQueueTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/test/library_builder/stubs
  ${REPO_ROOT}/test/sync_extensions/stubs
  ${REPO_ROOT}/src
)
target_link_libraries(ReadwiseSessionQueueTest PRIVATE
  crosspoint_test_common
  plugin_event_budget_arduinojson
  GTest::gtest_main
)
gtest_discover_tests(ReadwiseSessionQueueTest)

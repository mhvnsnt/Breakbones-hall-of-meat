add_executable(tests tests/unit/test_a.cpp)
target_sources(more PRIVATE
  tests/unit/test_b.cpp)

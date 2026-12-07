#pragma once

// A minimal test runner: each TEST registers itself, and CHECK records failures with their line.
#include <Arduino.h>

#include <cstdio>
#include <functional>
#include <vector>

struct TestCase {
  const char* name;
  std::function<void()> run;
};

inline std::vector<TestCase>& testCases() {
  static std::vector<TestCase> cases;
  return cases;
}

inline int& testFailures() {
  static int failures = 0;
  return failures;
}

struct TestRegistration {
  TestRegistration(const char* name, std::function<void()> run) { testCases().push_back({name, run}); }
};

#define TEST(name)                                          \
  static void name();                                       \
  static TestRegistration name##_registration(#name, name); \
  static void name()

#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
      ++testFailures();                                                           \
    }                                                                             \
  } while (0)

inline bool same(const String& actual, const char* expected) {
  if (actual == expected) return true;
  std::printf("    got \"%s\", expected \"%s\"\n", actual.c_str(), expected);
  return false;
}

#define CHECK_TEXT(actual, expected) CHECK(same((actual), (expected)))

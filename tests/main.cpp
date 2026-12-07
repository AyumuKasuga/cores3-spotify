#include "check.h"

int main() {
  for (const auto& test : testCases()) {
    const int before = testFailures();
    test.run();
    std::printf("%s %s\n", testFailures() == before ? "ok  " : "FAIL", test.name);
  }
  std::printf("%zu tests, %d failed checks\n", testCases().size(), testFailures());
  return testFailures() ? 1 : 0;
}

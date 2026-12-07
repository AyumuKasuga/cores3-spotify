#pragma once

// A small stand-in for the Arduino core, enough to compile the firmware's parsing code on a
// computer. String mirrors the subset of Arduino's String API that those files use.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

class String {
 public:
  String() = default;
  String(const char* value) : data(value ? value : "") {}
  String(const std::string& value) : data(value) {}
  explicit String(char value) : data(1, value) {}
  explicit String(int value) : data(std::to_string(value)) {}
  explicit String(unsigned value) : data(std::to_string(value)) {}
  explicit String(long value) : data(std::to_string(value)) {}
  explicit String(unsigned long value) : data(std::to_string(value)) {}

  String& operator=(const char* value) {
    data = value ? value : "";
    return *this;
  }

  unsigned length() const { return data.size(); }
  bool isEmpty() const { return data.empty(); }
  const char* c_str() const { return data.c_str(); }
  bool reserve(unsigned size) {
    data.reserve(size);
    return true;
  }
  char operator[](unsigned index) const { return index < data.size() ? data[index] : 0; }
  char& operator[](unsigned index) { return data[index]; }
  const char* begin() const { return data.data(); }
  const char* end() const { return data.data() + data.size(); }

  bool concat(const char* value) {
    data += value ? value : "";
    return true;
  }
  bool concat(const char* value, unsigned size) {
    data.append(value, size);
    return true;
  }
  bool concat(const String& value) {
    data += value.data;
    return true;
  }
  bool concat(char value) {
    data += value;
    return true;
  }
  String& operator+=(const String& value) {
    data += value.data;
    return *this;
  }
  String& operator+=(const char* value) {
    data += value;
    return *this;
  }
  String& operator+=(char value) {
    data += value;
    return *this;
  }

  int indexOf(char value, unsigned from = 0) const { return position(data.find(value, from)); }
  int indexOf(const String& value, unsigned from = 0) const { return position(data.find(value.data, from)); }
  int lastIndexOf(char value) const { return position(data.rfind(value)); }
  String substring(unsigned from) const { return from < data.size() ? data.substr(from) : std::string(); }
  String substring(unsigned from, unsigned to) const {
    if (from > to) std::swap(from, to);
    if (from >= data.size()) return String();
    return data.substr(from, std::min<size_t>(to, data.size()) - from);
  }
  bool startsWith(const String& prefix) const { return data.compare(0, prefix.data.size(), prefix.data) == 0; }
  bool endsWith(const String& suffix) const {
    return data.size() >= suffix.data.size() &&
           data.compare(data.size() - suffix.data.size(), suffix.data.size(), suffix.data) == 0;
  }
  bool equals(const String& other) const { return data == other.data; }
  bool equalsIgnoreCase(const String& other) const {
    return data.size() == other.data.size() &&
           std::equal(data.begin(), data.end(), other.data.begin(), [](char a, char b) {
             return tolower(uint8_t(a)) == tolower(uint8_t(b));
           });
  }
  int compareTo(const String& other) const { return data.compare(other.data); }
  void trim() {
    const auto first = data.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
      data.clear();
      return;
    }
    data = data.substr(first, data.find_last_not_of(" \t\r\n") - first + 1);
  }
  void toLowerCase() {
    for (char& c : data) c = tolower(uint8_t(c));
  }
  void remove(unsigned index) {
    if (index < data.size()) data.erase(index);
  }
  void remove(unsigned index, unsigned count) {
    if (index < data.size()) data.erase(index, count);
  }
  long toInt() const { return strtol(data.c_str(), nullptr, 10); }

  friend bool operator==(const String& a, const String& b) { return a.data == b.data; }
  friend bool operator==(const String& a, const char* b) { return a.data == b; }
  friend bool operator!=(const String& a, const String& b) { return a.data != b.data; }
  friend bool operator!=(const String& a, const char* b) { return a.data != b; }
  friend bool operator<(const String& a, const String& b) { return a.data < b.data; }
  friend String operator+(const String& a, const String& b) { return a.data + b.data; }
  friend String operator+(const String& a, const char* b) { return a.data + b; }
  friend String operator+(const char* a, const String& b) { return a + b.data; }
  friend String operator+(const String& a, char b) { return a.data + b; }

 private:
  std::string data;
  static int position(size_t found) { return found == std::string::npos ? -1 : int(found); }
};

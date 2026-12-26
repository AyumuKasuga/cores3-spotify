#pragma once

// Passes data between tasks. For state that spans several variables, use a Mutex with std::lock_guard.
#include <Arduino.h>
#include <memory>
#include <mutex>

constexpr uint32_t WaitForever = UINT32_MAX;

// Like std::mutex, which would add almost 5 KB of error handling to the firmware.
class Mutex {
 public:
  void lock() { xSemaphoreTake(handle, portMAX_DELAY); }
  void unlock() { xSemaphoreGive(handle); }

 private:
  StaticSemaphore_t storage;
  SemaphoreHandle_t handle = xSemaphoreCreateMutexStatic(&storage);
};

// Hands values over to another task. It never blocks the sender.
template <typename T>
class Mailbox {
 public:
  bool create(size_t slots) {
    queue = xQueueCreate(slots, sizeof(T*));
    return queue;
  }
  // For a failed start. Afterwards, sending fails and nothing arrives.
  void remove() {
    while (receive()) {}
    if (queue) vQueueDelete(queue);
    queue = nullptr;
  }
  bool full() const { return !queue || !uxQueueSpacesAvailable(queue); }
  // Returns false and drops the value when there's no room.
  bool send(T value) {
    if (!queue) return false;
    auto item = std::make_unique<T>(std::move(value));
    T* raw = item.get();
    if (xQueueSend(queue, &raw, 0) != pdPASS) return false;
    item.release();
    return true;
  }
  // Replaces a value that hasn't been read yet. For mailboxes with one slot and one sender.
  void sendLatest(T value) {
    receive();
    send(std::move(value));
  }
  // The oldest value, or null if none arrives within `waitMs`.
  std::unique_ptr<T> receive(uint32_t waitMs = 0) {
    T* raw = nullptr;
    if (queue) xQueueReceive(queue, &raw, waitMs == WaitForever ? portMAX_DELAY : pdMS_TO_TICKS(waitMs));
    return std::unique_ptr<T>(raw);
  }

 private:
  QueueHandle_t queue = nullptr;
};

// A value that several tasks read and change.
template <typename T>
class Shared {
 public:
  T copy() const {
    std::lock_guard<Mutex> hold(lock);
    return value;
  }
  // Calls change(value). Keep it short, because the other tasks wait.
  template <typename Change>
  void update(Change change) {
    std::lock_guard<Mutex> hold(lock);
    change(value);
  }

 private:
  mutable Mutex lock;
  T value;
};

#pragma once

#include "include/internal/cef_types.h"

class MacCefAutoreleasePool {
 public:
  MacCefAutoreleasePool();
  ~MacCefAutoreleasePool();
  MacCefAutoreleasePool(const MacCefAutoreleasePool &) = delete;
  MacCefAutoreleasePool &operator=(const MacCefAutoreleasePool &) = delete;

 private:
  void *pool_;
};

bool MacCefInstallApplicationProtocol();
void MacCefRestoreApplicationClass();
bool MacCefTranslateKey(cef_key_event_t &event, int key);

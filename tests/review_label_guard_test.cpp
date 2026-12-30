// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan_io.h"

#include <cassert>
#include <thread>

int main() {
  {
    std::shared_lock walk(ScanIO());
    std::thread listing([] { assert(!TryLabelRead()); });
    listing.join();
  }
  auto retry = TryLabelRead();
  assert(retry);
  std::thread scanner([] { assert(!ScanIO().try_lock_shared()); });
  scanner.join();
}

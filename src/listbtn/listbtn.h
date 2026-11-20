#ifndef VELOSCROLL_LISTBTN_H
#define VELOSCROLL_LISTBTN_H

// ListButtonPresses: open an input device and print every key event (code value) it emits while
// you press its buttons, for setting SCROLL_BTN / SCROLL_BTN_H / DISABLED_BTN in config.ini.
// Movement/scroll events are filtered out. The C++ port of helpers/ListButtonPresses.py. Uses the
// global device factory (injectable for tests); the read loop blocks until `stop` is set.

#include <string>

#include "config.h"

namespace veloscroll {
int runListButtonPresses(const std::string& deviceArg, StopEvent* stop);
}  // namespace veloscroll

#endif  // VELOSCROLL_LISTBTN_H

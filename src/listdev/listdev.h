#ifndef VELOSCROLL_LISTDEV_H
#define VELOSCROLL_LISTDEV_H

// ListDeviceNames: list every /dev/input/event* node with its name and USB vendor/product ID
// pair, for setting DEVICE_MATCH / NAME_MATCH in config.ini. The C++ port of
// helpers/ListDeviceNames.py. Uses the global device factories (injectable for tests).

namespace veloscroll {
int runListDeviceNames();
}  // namespace veloscroll

#endif  // VELOSCROLL_LISTDEV_H

#include "listdev/listdev.h"

// Standalone replacement for the inline snippet in README "Finding your device name & activation
// button": prints every /dev/input/event* node with its name and USB vendor/product ID pair.
int main() { return veloscroll::runListDeviceNames(); }

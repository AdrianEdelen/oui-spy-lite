#ifndef RUNNER_CARD_FORMAT_H_
#define RUNNER_CARD_FORMAT_H_

#include <flutter_linux/flutter_linux.h>

// Answers formatCard {disk, size}, channel ouispy/desk, when it is done: the SD card
// /dev/sdb made FAT32 for a Recon, with nothing on it. An error's code is one the app
// knows: gone, locked, denied, busy, other.
void card_format(FlMethodCall* call);

#endif  // RUNNER_CARD_FORMAT_H_

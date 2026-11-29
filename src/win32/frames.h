#pragma once

#include <stdint.h>

// called as each frame is presented, with how long presenting it took
void frames_presented(uint64_t presenting);

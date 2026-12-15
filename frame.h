// FruitBasket BC7 mode 6 display frames. GPL-3.0-or-later.
#pragma once
#include <stdint.h>
#include "video_player.h"

void encode_video_frame(const uint8_t rgba[VIDEO_RGBA_BYTES], uint8_t bc7[VIDEO_BC7_BYTES]);

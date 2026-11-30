#pragma once

#include "config/CemuConfig.h"
#include "util/Socket/Socket.h"
#include <cstdint>
#include <vector>

namespace GamepadRTPStream::Platform
{
void Shutdown();
void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height);
}

#pragma once

#include <cstdint>
#include <vector>

namespace GamepadRTPStream
{
	bool ShouldCaptureFrame();
	void Shutdown();
	void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height);
}

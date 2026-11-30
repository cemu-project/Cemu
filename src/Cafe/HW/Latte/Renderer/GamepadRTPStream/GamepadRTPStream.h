#pragma once

#include <cstdint>
#include <vector>

class MetalRenderer;
namespace MTL { class Texture; }

namespace GamepadRTPStream
{
	bool ShouldCaptureFrame();
	void Shutdown();
	void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height);
	void SendNAL(const uint8_t* nal, size_t size, uint64_t timestampUs, bool marker);
	void SubmitMetalFrame(MetalRenderer* renderer, MTL::Texture* texture);
}

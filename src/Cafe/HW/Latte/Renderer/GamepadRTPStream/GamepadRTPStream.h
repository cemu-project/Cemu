#pragma once

#include <cstdint>

#ifdef ENABLE_METAL
class MetalRenderer;
namespace MTL { class Texture; }
#endif

namespace GamepadRTPStream
{
	bool ShouldCaptureFrame();
	void Shutdown();
	void SendNAL(const uint8_t* nal, size_t size, uint64_t timestampUs, bool marker);
#ifdef ENABLE_METAL
	void SubmitMetalFrame(MetalRenderer* renderer, MTL::Texture* texture);
#endif
}

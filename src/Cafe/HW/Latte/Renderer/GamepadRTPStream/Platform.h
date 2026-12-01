#pragma once

#include "config/CemuConfig.h"
#include "util/Socket/Socket.h"
#include <cstdint>

#ifdef ENABLE_METAL
class MetalRenderer;
namespace MTL { class Texture; }
#endif

namespace GamepadRTPStream::Platform
{
void Shutdown();
#ifdef ENABLE_METAL
void SubmitMetalFrame(MetalRenderer* renderer, MTL::Texture* texture);
#endif
}

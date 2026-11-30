#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/GamepadRTPStream.h"
#include "config/CemuConfig.h"
#include "util/highresolutiontimer/HighResolutionTimer.h"
#include <atomic>
#include <mutex>

#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/Platform.h"

namespace
{
std::atomic<uint64_t> s_lastCaptureUs{};
}

namespace GamepadRTPStream
{
bool ShouldCaptureFrame()
{
	if (!GetConfig().host_gamepad_screen_rtp)
		return false;

	const uint64_t frameIntervalUs =
		1000000 / std::max<sint32>(GetConfig().rtp_fps, 1) - 1000;
	const uint64_t now = HighResolutionTimer::ticksToMicroseconds(
		HighResolutionTimer::now().getTick());
	uint64_t previous = s_lastCaptureUs.load(std::memory_order_relaxed);
	if (frameIntervalUs > 0 && (now < previous || now - previous < frameIntervalUs))
		return false;

	return s_lastCaptureUs.compare_exchange_strong(
		previous, now, std::memory_order_relaxed, std::memory_order_relaxed);
}

void Shutdown()
{
	Platform::Shutdown();
}

void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height)
{
	if (!GetConfig().host_gamepad_screen_rtp || rgbData.empty() || width <= 0 || height <= 0)
		return;
	Platform::SubmitFrame(std::move(rgbData), width, height);
}
}

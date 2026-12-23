#pragma once

namespace HostTime
{
	std::chrono::steady_clock::time_point Now();
	uint32 NowMilliseconds();
}

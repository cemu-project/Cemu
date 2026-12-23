#include "Cafe/HostTime.h"
#include "Cafe/HW/Espresso/PPCState.h"

namespace HostTime
{
	std::chrono::steady_clock::time_point Now()
	{
		return std::chrono::steady_clock::time_point(std::chrono::nanoseconds(PPCTimer_TscToNanoseconds(PPCTimer_GetPausableTsc())));
	}
}

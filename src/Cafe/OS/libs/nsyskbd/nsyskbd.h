#include "Cafe/OS/RPL/COSModule.h"

namespace nsyskbd
{
	COSModule* GetModule();

	void SetHostKeyState(uint8 usage, bool pressed, uint32 unicode = 0);
	void ReleaseHostKeys();
	bool IsHostKeyboardConnected();
}


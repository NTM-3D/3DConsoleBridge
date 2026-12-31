#pragma once

#include <string>

// Which USB the card at this Windows path really runs at: 3, or 2 for anything slower. 0 = not
// known, such as for a card that isn't connected by USB.
int UsbGeneration(const std::wstring &devicePath);

#pragma once

#include <windows.h>

namespace overlay {

bool InitHook(HMODULE self_module);
void ShutdownHook();

} // namespace overlay

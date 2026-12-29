#pragma once

#include <string>

namespace sx::preview
{
// The GPU's video pictures against the CPU's, and the sharpness comparison (gpu_conv.cpp). 0 when all is well.
int run_gpuconv(const std::string &out);
} // namespace sx::preview

#pragma once

#include <string>

namespace Gzip
{

    bool Decompress(const std::string& data, std::string& out);

    bool LooksGzipped(const std::string& data);
}

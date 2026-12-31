#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace emu {
// Pictures of 3 bytes per pixel. The compression is simple, but works well for screens.
std::vector<uint8_t> encode_png(int width, int height, const uint8_t* rgb);
bool write_file(const std::string& path, const void* data, size_t size);
bool read_file(const std::string& path, std::vector<uint8_t>& out);
}  // namespace emu

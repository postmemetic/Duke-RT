#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>

namespace
{
	constexpr uint32_t kSpirvMagic = 0x07230203u;
	constexpr uint32_t kSpirvHeaderWords = 5u;
	constexpr uint32_t kOpFunction = 54u;
	constexpr uint32_t kOpFunctionWords = 5u;
	constexpr uint32_t kFunctionControlDontInlineBit = 0x2u;
}

int main(int argc, char** argv)
{
	if (argc != 2 || argv[1] == nullptr || argv[1][0] == '\0')
	{
		std::fprintf(stderr, "Usage: %s <spirv-file>\n", argc > 0 && argv[0] ? argv[0] : "spirv_clear_dontinline");
		return 1;
	}

	const char* path = argv[1];
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	if (!in)
	{
		std::fprintf(stderr, "spirv_clear_dontinline: failed to open '%s' for reading\n", path);
		return 1;
	}

	const std::streamoff byteSize = in.tellg();
	if (byteSize < static_cast<std::streamoff>(kSpirvHeaderWords * sizeof(uint32_t)) ||
		(byteSize % static_cast<std::streamoff>(sizeof(uint32_t))) != 0)
	{
		std::fprintf(stderr, "spirv_clear_dontinline: invalid SPIR-V size (%lld bytes) in '%s'\n",
			static_cast<long long>(byteSize), path);
		return 1;
	}

	std::vector<uint32_t> words(static_cast<size_t>(byteSize) / sizeof(uint32_t));
	in.seekg(0, std::ios::beg);
	if (!in.read(reinterpret_cast<char*>(words.data()), byteSize))
	{
		std::fprintf(stderr, "spirv_clear_dontinline: failed to read '%s'\n", path);
		return 1;
	}
	in.close();

	if (words[0] != kSpirvMagic)
	{
		std::fprintf(stderr, "spirv_clear_dontinline: bad SPIR-V magic 0x%08x in '%s'\n", words[0], path);
		return 1;
	}

	size_t idx = kSpirvHeaderWords;
	uint32_t clearedCount = 0;
	while (idx < words.size())
	{
		const uint32_t header = words[idx];
		const uint32_t wordCount = header >> 16u;
		const uint32_t opcode = header & 0xFFFFu;
		if (wordCount == 0 || idx + wordCount > words.size())
		{
			std::fprintf(stderr, "spirv_clear_dontinline: malformed instruction at word %zu (wc=%u op=%u) in '%s'\n",
				idx, wordCount, opcode, path);
			return 1;
		}
		if (opcode == kOpFunction && wordCount == kOpFunctionWords)
		{
			if ((words[idx + 3] & kFunctionControlDontInlineBit) != 0u)
			{
				words[idx + 3] &= ~kFunctionControlDontInlineBit;
				clearedCount++;
			}
		}
		idx += wordCount;
	}

	if (clearedCount == 0)
	{
		return 0;
	}

	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out || !out.write(reinterpret_cast<const char*>(words.data()), byteSize))
	{
		std::fprintf(stderr, "spirv_clear_dontinline: failed to write '%s'\n", path);
		return 1;
	}
	return 0;
}

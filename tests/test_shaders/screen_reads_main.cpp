// Applies graphics/metal/spirv_screen_reads.hpp to a module, for screen_reads_exec_test.py.
//   screen_reads_main <in.spv> <out.spv> <word of the constants with the screen's width>
// Prints how many reads were changed.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "../../runtime/graphics/metal/spirv_screen_reads.hpp"

int main(int argc, char** argv) {
    using namespace machlator::gfx::metal;
    if (argc != 4) return 2;
    screen_size_reads().functions = {"md_12ab", ""};  // an empty name must not mean every function
    if (!screen_size_reads_apply("md_12abcd::main0") || screen_size_reads_apply("md_12ac") || screen_size_reads_apply("md_12")) return 3;
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> words(bytes.size() / 4);
    for (size_t i = 0; i < words.size() * 4; ++i) reinterpret_cast<char*>(words.data())[i] = bytes[i];
    const std::vector<uint32_t> before = words;
    const uint32_t reads = scale_screen_size_reads(words, static_cast<uint32_t>(std::atoi(argv[3])));
    if (reads == 0 && words != before) return 4;  // "left alone" is meant to the word
    std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
    std::printf("%u\n", reads);
    return 0;
}

#include "TintTranslator.hpp"
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    const auto length = in.tellg();
    if (!in || length < 20 || length > 32 * 1024 * 1024 || length % 4 != 0) {
        std::cerr << "Invalid SPIR-V file\n";
        return 2;
    }
    std::vector<uint32_t> words(static_cast<size_t>(length) / 4);
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(words.data()), length))
        return 2;
    std::string wgsl, error;
    if (!perlin::jshader::TranslateWithTint(words, wgsl, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << wgsl;
    return 0;
}

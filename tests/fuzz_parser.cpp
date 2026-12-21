// Deterministic mutation fuzzer for the lexer + parser: any input may be rejected, none may crash or hang.
//   usage: fuzz_parser <seed dir> [iterations] [rng seed]
// On a crash, the offending input is in fuzz_last_input.nz (current directory).
#include "Lexer.hpp"
#include "Parser.hpp"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::recursive_directory_iterator(argv[1]))
        if (e.path().extension() == ".nz") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::vector<std::string> seeds;
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        seeds.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (seeds.empty()) return 2;

    const long iterations = argc > 2 ? std::atol(argv[2]) : 20000;
    std::mt19937 rng(argc > 3 ? static_cast<unsigned>(std::atol(argv[3])) : 1u);
    auto pick = [&](size_t n) { return n ? static_cast<size_t>(rng() % n) : size_t(0); };
    const char* tokens[] = {"{", "}", "(", ")", "[", "]", "<", ">", "\"", "'", "/*", "//", ";", ",", "?", ":",
                            "class ", "try ", "catch ", "if ", "for ", "return ", "new ", "=", "+", "-", "."};
    std::cerr.setstate(std::ios::failbit);   // thousands of expected syntax errors

    for (long i = 0; i < iterations; ++i) {
        std::string s = seeds[pick(seeds.size())];
        for (size_t m = 1 + pick(8); m > 0; --m) {
            const size_t at = pick(s.size() + 1);
            switch (pick(6)) {
                case 0: s.erase(at, 1 + pick(40)); break;
                case 1: s.insert(at, tokens[pick(std::size(tokens))]); break;
                case 2: s.insert(at, s.substr(pick(s.size()), pick(200))); break;
                case 3: s.insert(at, 1, static_cast<char>(rng() & 0xFF)); break;
                case 4: s.resize(at); break;
                default: {                          // deep nesting
                    const char* t = tokens[pick(8)];
                    for (size_t k = pick(3000); k > 0; --k) s.insert(at, t);
                }
            }
            if (s.size() > 100000) s.resize(100000);
        }
        std::ofstream("fuzz_last_input.nz", std::ios::binary) << s;
        try {
            nz::Lexer lexer(s);
            nz::Parser parser(lexer);
            parser.parseCompilationUnit("fuzz.nz");
        } catch (const std::exception&) {
            // a reported failure is acceptable; a crash is not
        }
    }
    std::cout << "fuzz_parser: " << iterations << " inputs, no crash\n";
    return 0;
}

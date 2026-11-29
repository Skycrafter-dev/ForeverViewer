#include "engine/resources/plug_file.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native file registry fixture");
        std::ifstream input(argv[1]); Check(bool(input), "Missing native file registry fixture");
        std::string line; unsigned names = 0, types = 0;
        while (std::getline(input, line)) {
            if (line.empty() || line.front() == '#') continue;
            std::istringstream row(line);
            char kind; std::string text, id, extension;
            Check(bool(row >> kind >> text >> id), "Malformed registry fixture");
            if (kind == 'N') {
                std::u16string name;
                if (text != "-") {
                    Check(text.size() % 4 == 0, "Invalid UTF-16 fixture");
                    for (std::size_t i = 0; i < text.size(); i += 4)
                        name.push_back(static_cast<char16_t>(std::stoul(text.substr(i, 4), nullptr, 16)));
                }
                CFastStringInt filename; filename.Assign(std::move(name));
                Check(CPlugFile::GetClassIdFromFileName(filename) == std::stoul(id, nullptr, 16),
                      "Original ordered filename classification mismatch");
                ++names;
            } else {
                Check(kind == 'T' && bool(row >> extension), "Malformed registered type");
                Check(CPlugFile::GetClassIdFromFileName(CFastStringInt(("Source" + text).c_str())) ==
                      std::stoul(id, nullptr, 16), "Original registered class mismatch");
                Check(CPlugFile::GetFileFullExtFromClassId(std::stoul(id, nullptr, 16)) == extension,
                      "Original first-alias lookup mismatch");
                ++types;
            }
        }
        Check(names == 7600 && types == 37, "Incomplete native registry corpus");
        for (u32 id : {0u, 0xffffffffu, 0x09040000u, 0x09074001u})
            Check(std::string(CPlugFile::GetFileFullExtFromClassId(id)) == ".unknown", "Unknown type has an extension");
        Check(CPlugFile::GetClassIdFromFileName(CFastStringInt("Portable.bmp")) == 0xffffffffu &&
              CPlugFile::GetAssetTypeFromFileName(CFastStringInt("Portable.bmp")) == AssetType::PlugFileImg,
              "Strict native registry must not remove the existing portable image-family extension");
        std::cout << names << " original filename cases and " << types << " registrations matched exactly\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}

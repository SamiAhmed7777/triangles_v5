#include "../../src/tor/tor_state_rename_macos.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

static std::string Read(const fs::path& path)
{
    std::ifstream input(path);
    std::string result;
    std::getline(input, result);
    return result;
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 1;
    const fs::path root = argv[1], state = root / "state";
    const fs::path claimedFile = root / "state.legacy-dir-file";
    const fs::path claimedDir = root / "state.legacy-dir-directory";
    const fs::path freeName = root / "state.legacy-dir-free";
    fs::create_directory(state);
    fs::create_directory(claimedDir); // Plain rename could overwrite this empty directory.
    std::ofstream(state / "history") << "original history";
    std::ofstream(claimedFile) << "incumbent";
    for (const auto& claimed : {claimedFile, claimedDir}) {
        if (tor_state::RenameExclusive(state.c_str(), claimed.c_str()) != std::errc::file_exists ||
            Read(state / "history") != "original history")
            return 2;
    }
    if (Read(claimedFile) != "incumbent" || !fs::is_empty(claimedDir) ||
        tor_state::RenameExclusive(state.c_str(), freeName.c_str()) ||
        fs::exists(state) || Read(freeName / "history") != "original history")
        return 3;
    std::ofstream(state) << "new file";
    if (Read(state) != "new file")
        return 4;
    std::cout << "PASS: the Darwin migration preserved occupied names and the original history\n";
    return 0;
}

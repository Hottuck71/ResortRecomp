// Wii saves from outside the recomp: a data.bin (what a Wii writes to an SD card from Data Management, and what
// Dolphin's "Export Wii Save" writes), and Dolphin's own save folders. See wii_save.cpp.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wii_save {

struct File {
    std::string name;          // path inside the title's data folder, "/" between folders
    std::vector<uint8_t> data; // empty for a folder
    bool folder = false;
};

// Reads a data.bin. On success fills title (e.g. 0x0001000052535045 for Wii Sports USA), banner (banner.bin) and
// files, and returns ""; otherwise a sentence saying what's wrong.
std::string read_data_bin(const std::filesystem::path& path, uint64_t* title, std::vector<uint8_t>* banner,
                          std::vector<File>* files);

// Makes a data.bin from a title's save files: tests use it to check read_data_bin against its own writing.
// The certificates a real Wii checks are left out, so a Wii won't take it; Dolphin and this reader do.
std::vector<uint8_t> write_data_bin(uint64_t title, const std::vector<uint8_t>& banner, const std::vector<File>& files);

// Dolphin's Wii folders ("...\Dolphin Emulator\Wii") on this PC, the likeliest first: a portable Dolphin's User
// folder next to dolphin_exe_dir (if given), then the usual places in AppData and Documents.
std::vector<std::filesystem::path> dolphin_wii_folders(const std::filesystem::path& dolphin_exe_dir);

int self_test(); // failures

}  // namespace wii_save

// A data.bin, as WiiBrew's "Savegame Files" page and Dolphin's WiiSave.cpp describe it:
//   0x0000  0xF0C0 bytes, AES-128-CBC with the SD key and IV: the title (u64), the banner's size (u32), permissions,
//           an MD5, then banner.bin itself from 0x20
//   0xF0C0  the "Bk" header, 0x80 bytes in the clear: 0x70, 'Bk' 0x0001, the console's id, the number of files and
//           their size, ..., the title again at 0x60
//   0xF140  each file: a 0x80 byte header in the clear (magic 0x03ADF17E, size, permissions, attributes, type 1 file
//           or 2 folder, a 0x40 byte name, padding, its IV at 0x50), then its data, rounded up to 64 bytes and
//           encrypted with the SD key and that IV
//   then certificates and signatures, which this doesn't need.
#include "wii_save.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace fs = std::filesystem;

namespace wii_save {
namespace {

const uint8_t kSdKey[16] = {0xAB, 0x01, 0xB9, 0xD8, 0xE1, 0x62, 0x2B, 0x08, 0xAF, 0xBA, 0xD8, 0x4D, 0xBF, 0xC2, 0xA5, 0x5D};
const uint8_t kSdIv[16] = {0x21, 0x67, 0x12, 0xE6, 0xAA, 0x1F, 0x68, 0x9F, 0x95, 0xC5, 0xA2, 0x23, 0x24, 0xDC, 0x6A, 0x98};
constexpr size_t kHeaderSize = 0xF0C0, kBkSize = 0x80, kFileHeaderSize = 0x80;
constexpr uint32_t kBkMagic = 0x426B0001, kFileMagic = 0x03ADF17E;

uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }
void put32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
void put64(uint8_t* p, uint64_t v) { put32(p, uint32_t(v >> 32)); put32(p + 4, uint32_t(v)); }

// AES-128-CBC over whole 16-byte blocks, in place, with Windows' own AES.
bool aes_cbc(uint8_t* data, size_t size, const uint8_t key[16], const uint8_t iv_in[16], bool encrypt) {
    if (size % 16) return false;
    if (!size) return true;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE k = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0 &&
              BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0) == 0 &&
              BCryptGenerateSymmetricKey(alg, &k, nullptr, 0, (PUCHAR)key, 16, 0) == 0;
    if (ok) {
        uint8_t iv[16];
        std::memcpy(iv, iv_in, 16);
        ULONG done = 0;
        ok = (encrypt ? BCryptEncrypt(k, data, ULONG(size), nullptr, iv, 16, data, ULONG(size), &done, 0)
                      : BCryptDecrypt(k, data, ULONG(size), nullptr, iv, 16, data, ULONG(size), &done, 0)) == 0 &&
             done == size;
    }
    if (k) BCryptDestroyKey(k);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

size_t round64(size_t n) { return (n + 63) & ~size_t(63); }

// A name from a file header is only used if it stays inside the save folder.
bool safe_name(const std::string& n) {
    if (n.empty() || n[0] == '/' || n.find('\\') != std::string::npos || n.find(':') != std::string::npos) return false;
    size_t at = 0;
    while (at <= n.size()) {
        size_t slash = n.find('/', at);
        std::string part = n.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
        if (part.empty() || part == "." || part == "..") return false;
        if (slash == std::string::npos) break;
        at = slash + 1;
    }
    return true;
}

}  // namespace

std::string read_data_bin(const fs::path& path, uint64_t* title, std::vector<uint8_t>* banner, std::vector<File>* files) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "That file couldn't be opened.";
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), {});
    if (b.size() < kHeaderSize + kBkSize) return "That file is too small to be a Wii save (data.bin).";
    std::vector<uint8_t> head(b.begin(), b.begin() + kHeaderSize);
    if (!aes_cbc(head.data(), head.size(), kSdKey, kSdIv, false)) return "Windows couldn't decrypt the save.";
    const uint8_t* bk = b.data() + kHeaderSize;
    if (be32(bk) != 0x70 || be32(bk + 4) != kBkMagic)
        return "That isn't a Wii save in the SD card format (data.bin from a Wii's Data Management or Dolphin's "
               "Export Wii Save).";
    *title = be64(head.data());
    if (*title != be64(bk + 0x60)) return "The save's two copies of its game's ID disagree: the file is damaged.";
    uint32_t banner_size = be32(head.data() + 8);
    if (banner_size > kHeaderSize - 0x20) return "The save's banner has an impossible size: the file is damaged.";
    banner->assign(head.begin() + 0x20, head.begin() + 0x20 + banner_size);
    uint32_t count = be32(bk + 0x0C);
    if (count > 1000) return "The save says it has more files than a Wii save can: the file is damaged.";
    size_t at = kHeaderSize + kBkSize;
    files->clear();
    for (uint32_t i = 0; i < count; i++) {
        if (at + kFileHeaderSize > b.size()) return "The save ends before all its files: it's cut short.";
        const uint8_t* fh = b.data() + at;
        if (be32(fh) != kFileMagic) return "A file in the save has a damaged header.";
        uint32_t size = be32(fh + 4);
        uint8_t type = fh[0x0A];
        char name[0x41] = {};
        std::memcpy(name, fh + 0x0B, 0x40);
        File f;
        f.name = name;
        if (!safe_name(f.name)) return "A file in the save has a name that can't be used (" + f.name + ").";
        at += kFileHeaderSize;
        if (type == 2) {
            f.folder = true;
        } else if (type == 1) {
            size_t padded = round64(size);
            if (at + padded > b.size()) return "The save ends inside " + f.name + ": it's cut short.";
            std::vector<uint8_t> data(b.begin() + at, b.begin() + at + padded);
            if (!aes_cbc(data.data(), data.size(), kSdKey, fh + 0x50, false)) return "Windows couldn't decrypt " + f.name + ".";
            data.resize(size);
            f.data = std::move(data);
            at += padded;
        } else {
            return "A file in the save is of an unknown kind.";
        }
        files->push_back(std::move(f));
    }
    return "";
}

std::vector<uint8_t> write_data_bin(uint64_t title, const std::vector<uint8_t>& banner, const std::vector<File>& files) {
    std::vector<uint8_t> out(kHeaderSize + kBkSize, 0);
    put64(out.data(), title);
    put32(out.data() + 8, uint32_t(banner.size()));
    out[0x0C] = 0x3C;
    std::memcpy(out.data() + 0x20, banner.data(), std::min(banner.size(), kHeaderSize - 0x20));
    aes_cbc(out.data(), kHeaderSize, kSdKey, kSdIv, true);
    uint8_t* bk = out.data() + kHeaderSize;
    put32(bk, 0x70);
    put32(bk + 4, kBkMagic);
    put32(bk + 0x0C, uint32_t(files.size()));
    put64(bk + 0x60, title);
    size_t total = 0;
    for (const File& f : files) {
        uint8_t fh[kFileHeaderSize] = {};
        put32(fh, kFileMagic);
        put32(fh + 4, uint32_t(f.data.size()));
        fh[8] = 0x3C;
        fh[0x0A] = f.folder ? 2 : 1;
        std::memcpy(fh + 0x0B, f.name.c_str(), std::min<size_t>(f.name.size(), 0x40));
        for (int k = 0; k < 16; k++) fh[0x50 + k] = uint8_t(k * 37 + f.name.size());
        out.insert(out.end(), fh, fh + kFileHeaderSize);
        if (!f.folder) {
            std::vector<uint8_t> data = f.data;
            data.resize(round64(data.size()), 0);
            aes_cbc(data.data(), data.size(), kSdKey, fh + 0x50, true);
            out.insert(out.end(), data.begin(), data.end());
            total += data.size() + kFileHeaderSize;
        }
    }
    put32(out.data() + kHeaderSize + 0x10, uint32_t(total));
    return out;
}

std::vector<fs::path> dolphin_wii_folders(const fs::path& dolphin_exe_dir) {
    std::vector<fs::path> found, tried;
    auto add = [&](const fs::path& p) {
        std::error_code ec;
        for (const fs::path& t : tried)
            if (fs::equivalent(t, p, ec)) return;
        tried.push_back(p);
        if (fs::is_directory(p / "title", ec) || fs::is_directory(p / "shared2", ec)) found.push_back(p);
    };
    if (!dolphin_exe_dir.empty()) add(dolphin_exe_dir / "User" / "Wii"); // a portable Dolphin
    if (const char* appdata = std::getenv("APPDATA")) add(fs::u8path(appdata) / "Dolphin Emulator" / "Wii");
    if (const char* home = std::getenv("USERPROFILE")) {
        add(fs::u8path(home) / "Documents" / "Dolphin Emulator" / "Wii");
        add(fs::u8path(home) / "OneDrive" / "Documents" / "Dolphin Emulator" / "Wii");
    }
    return found;
}

int self_test() {
    int failures = 0;
    std::vector<File> files(2);
    files[0].name = "RPSports.dat";
    for (int i = 0; i < 5000; i++) files[0].data.push_back(uint8_t(i * 7));
    files[1].name = "folder";
    files[1].folder = true;
    std::vector<uint8_t> banner(0x72A0);
    for (size_t i = 0; i < banner.size(); i++) banner[i] = uint8_t(i);
    std::vector<uint8_t> bin = write_data_bin(0x0001000052535045ull, banner, files);
    fs::path tmp = fs::temp_directory_path() / "wii_save_selftest.bin";
    {
        std::ofstream o(tmp, std::ios::binary);
        o.write(reinterpret_cast<const char*>(bin.data()), std::streamsize(bin.size()));
    }
    uint64_t title = 0;
    std::vector<uint8_t> banner2;
    std::vector<File> files2;
    std::string err = read_data_bin(tmp, &title, &banner2, &files2);
    std::error_code ec;
    fs::remove(tmp, ec);
    bool ok = err.empty() && title == 0x0001000052535045ull && banner2 == banner && files2.size() == 2 &&
              files2[0].name == "RPSports.dat" && files2[0].data == files[0].data && files2[1].folder;
    std::printf("wii_save: data.bin round trip %s%s%s\n", ok ? "ok" : "FAILED", err.empty() ? "" : ": ", err.c_str());
    failures += !ok;
    bool names = safe_name("a/b.dat") && !safe_name("../x") && !safe_name("a/../x") && !safe_name("/x") && !safe_name("a\\x") && !safe_name("");
    std::printf("wii_save: names %s\n", names ? "ok" : "FAILED");
    failures += !names;
    return failures;
}

}  // namespace wii_save

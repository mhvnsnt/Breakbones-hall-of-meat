#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ipc {

void init();
void update();
void refresh_irq();
uint32_t read32(uint32_t ofs);
void write32(uint32_t ofs, uint32_t v);

// Configuration supplied by the loader.
struct Config {
    std::string disc_root;   // extracted partition (contains sys/ and files/)
    std::string nand_root;   // host directory backing the emulated NAND
    uint64_t title_id = 0;
    uint32_t ios_version = 0;
};
extern Config config;

}  // namespace ipc

namespace disc {
bool open(const std::string& root);
// Read from the game partition at a byte offset. Unmapped ranges read as 0.
bool read(uint64_t offset, uint8_t* dst, uint32_t len);
const std::string& root();
// True once the game has started reading a front-end screen file ending in `suffix`.
bool was_read(const char* suffix);
}  // namespace disc

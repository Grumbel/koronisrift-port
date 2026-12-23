// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests the disk layer with a synthetic image, no game data needed

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include <unistd.h>

#include "drive.hpp"

#define CHECK(expr)                                                   \
  do {                                                                \
    if (!(expr)) {                                                    \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                            \
    }                                                                 \
  } while (false)

namespace {

constexpr size_t TRACK_18 = 17 * 21 * 256;

/** Disk with a 300 byte file "TEST" on track 1, sectors 0 and 1 */
Bytes make_disk()
{
  Bytes disk(174848);
  uint8_t* dir = &disk[TRACK_18 + 256];
  dir[1] = 0xff;
  dir[2] = 0x82;
  dir[3] = 1;
  dir[4] = 0;
  for (int i = 0; i < 16; ++i) {
    dir[5 + i] = i < 4 ? static_cast<uint8_t>("TEST"[i]) : 0xa0;
  }
  disk[0] = 1; // next sector 1/1
  disk[1] = 1;
  disk[256] = 0; // last sector, 46 bytes
  disk[257] = 47;
  for (size_t i = 0; i < 300; ++i) {
    disk[i < 254 ? 2 + i : 256 + 2 + i - 254] = static_cast<uint8_t>(i);
  }
  return disk;
}

} // namespace

int main()
{
  CHECK(cbm_match("SP.*", "SP."));
  CHECK(cbm_match("S?.", "SP."));
  CHECK(!cbm_match("SP", "SP."));
  CHECK(!cbm_match("SP.", "SP"));

  D64 const disk(make_disk());
  CHECK(disk.entries().size() == 1);
  auto const file = disk.read("TE*");
  CHECK(file && file->size() == 300);
  CHECK((*file)[253] == 253 && (*file)[254] == 254 && (*file)[299] == 43);
  CHECK(!disk.read("NONE"));

  auto const dir =
    std::filesystem::temp_directory_path() / ("koronisrift-test-" + std::to_string(getpid()));
  Drive drive(disk, dir);
  CHECK(!drive.open("NONE"));
  CHECK(drive.read().error);
  CHECK(drive.open("TEST"));
  for (int i = 0; i < 299; ++i) {
    CHECK(!drive.read().eof);
  }
  auto const last = drive.read();
  CHECK(last.eof && !last.error && last.value == 43);
  CHECK(drive.read().error);

  // Saved files shadow the disk until scratched, any PETSCII name works
  std::string const name = "TEST/..\xdd '";
  CHECK(drive.save(name, {1, 2, 3}));
  CHECK(drive.load("TEST*")->size() == 3);
  CHECK(drive.load("TEST")->size() == 300);
  drive.command("S0:" + name);
  CHECK(drive.load("TEST*")->size() == 300);

  std::filesystem::remove(dir);
  return EXIT_SUCCESS;
}

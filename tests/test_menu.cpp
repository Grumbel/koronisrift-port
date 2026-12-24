// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests states of the machine and the menu, with a small program as ROM

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

#include "legend.hpp"
#include "menu.hpp"

#define CHECK(expr)                                                      \
  do {                                                                   \
    if (!(expr)) {                                                       \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                               \
    }                                                                    \
  } while (false)

namespace {

/** Counts at $0400 */
Roms make_roms()
{
  Roms roms{Bytes(0x2000), Bytes(0x2000), Bytes(0x1000)};
  uint8_t const program[] = {0xee, 0x00, 0x04, 0xd0, 0xfb, 0xee, 0x01, 0x04, 0x4c, 0x00, 0xe0};
  std::ranges::copy(program, roms.kernal.begin());
  roms.kernal[0x1ffd] = 0xe0; // reset
  std::fill(roms.basic.begin(), roms.basic.end(), uint8_t{0xa5});
  return roms;
}

int counter(Machine const& machine)
{
  return machine.sys().ram[0x400] | machine.sys().ram[0x401] << 8;
}

bool fails(Machine& machine, Bytes const& state)
{
  try {
    machine.load_state(state);
  } catch (std::runtime_error const&) {
    return true;
  }
  return false;
}

} // namespace

int main()
{
  using enum Menu::Input;
  namespace fs = std::filesystem;
  std::string pattern = (fs::temp_directory_path() / "koronis-test-XXXXXX").string();
  CHECK(mkdtemp(pattern.data()));
  fs::path const dir = pattern;
  struct Cleanup
  {
    fs::path path;
    ~Cleanup() { fs::remove_all(path); }
  } const cleanup{dir};

  Roms const roms = make_roms();
  Machine machine(roms, Drive(D64(Bytes(174848)), dir), 44100);
  machine.run(0.05);
  int const start = counter(machine);
  CHECK(start > 0);

  // The same happens again after loading, also in another machine
  Bytes const state = machine.save_state();
  machine.run(0.05);
  int const later = counter(machine);
  double const time = machine.time();
  CHECK(later > start);
  machine.load_state(state);
  CHECK(counter(machine) == start);
  machine.run(0.05);
  CHECK(counter(machine) == later && machine.time() == time);
  Machine other(roms, Drive(D64(Bytes(174848)), dir), 44100);
  other.load_state(state);
  other.run(0.05);
  CHECK(counter(other) == later);

  // No ROMs in the file
  Bytes const rom_part(64, 0xa5);
  CHECK(std::ranges::search(state, rom_part).empty());
  CHECK(machine.sys().rom_basic[0] == 0xa5);

  // Unusable files change nothing
  Bytes broken = state;
  broken[broken.size() / 2] ^= 1;
  CHECK(fails(machine, broken));
  broken = state;
  broken.pop_back();
  CHECK(fails(machine, broken));
  broken = state;
  broken[0] = 'X';
  CHECK(fails(machine, broken));
  CHECK(fails(machine, {}));
  CHECK(counter(machine) == later);

  // Menu: nothing to load yet, then save a new one
  Settings settings;
  SaveStates const states(dir / "states");
  Menu menu(states, machine, settings);
  auto const press = [&](std::initializer_list<Menu::Input> inputs) {
    for (auto const input : inputs) {
      menu.input(input);
    }
  };
  menu.open();
  press({DOWN, DOWN, CONFIRM, CONFIRM, DOWN});
  CHECK(menu.page() == Menu::Page::LOAD && menu.items().empty());
  press({BACK, UP, CONFIRM});
  CHECK(menu.page() == Menu::Page::SAVE && menu.items().size() == 1);
  press({CONFIRM});
  CHECK(menu.page() == Menu::Page::MAIN && menu.message() == "Saved");
  CHECK(states.list().size() == 1);

  // Overwrite: to keep it is the default
  machine.run(0.05);
  int const newest = counter(machine);
  press({DOWN, CONFIRM, DOWN, CONFIRM});
  CHECK(menu.page() == Menu::Page::OVERWRITE);
  press({CONFIRM});
  CHECK(menu.page() == Menu::Page::SAVE);
  states.load(states.list().front().path, other);
  CHECK(counter(other) == later);
  press({DOWN, CONFIRM, DOWN, CONFIRM});
  CHECK(menu.message() == "Saved" && states.list().size() == 1);
  states.load(states.list().front().path, other);
  CHECK(counter(other) == newest);

  // A second one, other files are not shown
  press({DOWN, CONFIRM, CONFIRM});
  std::ofstream(dir / "states" / "state-009.krs") << "something else";
  std::ofstream(dir / "states" / "notes.txt") << "something else";
  CHECK(states.list().size() == 2);

  // Loading continues the game
  machine.run(0.05);
  CHECK(!menu.take_loaded());
  press({DOWN, DOWN, CONFIRM, CONFIRM});
  CHECK(!menu.is_open() && menu.take_loaded() && !menu.take_loaded());
  CHECK(counter(machine) == newest);

  menu.open();
  press({DOWN, DOWN, DOWN, RIGHT});
  CHECK(settings.original_distance && menu.selected() == 3);
  press({CONFIRM});
  CHECK(!settings.original_distance && !settings.solid_objects);
  press({DOWN, LEFT});
  CHECK(settings.solid_objects && !settings.original_distance && menu.selected() == 4);
  press({CONFIRM});
  CHECK(!settings.solid_objects);
  press({DOWN, RIGHT, CONFIRM});
  CHECK(menu.page() == Menu::Page::SYMBOLS && !settings.solid_objects);
  press({BACK});
  press({BACK});
  CHECK(!menu.is_open());

  // Only with a headset there is one more setting
  CHECK(!settings.black_surroundings);
  Menu vr_menu(states, machine, settings, true);
  menu.open();
  vr_menu.open();
  CHECK(vr_menu.items().size() == menu.items().size() + 1);
  vr_menu.input(UP);
  vr_menu.input(CONFIRM);
  CHECK(settings.black_surroundings && vr_menu.items().back() == "Around cockpit: Black");
  vr_menu.input(LEFT);
  CHECK(!settings.black_surroundings && vr_menu.items().back() == "Around cockpit: Rift");

  CHECK((wrap_text("one two three", 7) == std::vector<std::string>{"one two", "three"}));
  CHECK((wrap_text("abcdef", 4) == std::vector<std::string>{"abcd", "ef"}));
  return EXIT_SUCCESS;
}

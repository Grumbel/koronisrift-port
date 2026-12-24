// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Run the game without window or sound, driven by a script on the command line

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <stdexcept>

#include <SDL3/SDL.h>
#include <epoxy/gl.h>

#include "gl_window.hpp"
#include "machine.hpp"
#include "menu.hpp"
#include "overlay.hpp"
#include "renderer.hpp"

namespace {

constexpr char USAGE[] =
  "Usage: koronis-headless ROM_DIR DISK.d64 SAVE_DIR [COMMAND]...\n"
  "\n"
  "Commands, times are emulated seconds:\n"
  "  skip-intro      Answer the crack intro and trainer pages\n"
  "  run:SECONDS     Run\n"
  "  until:HEX       Run until the code at this address is reached\n"
  "  key:HEX         Press and release a key\n"
  "  joy:HEX         Hold joystick 1, 1=up 2=down 4=left 8=right 10=fire\n"
  "  pad:LX,LY,RX,RY[,BUTTONS]  Hold a gamepad, sticks from -1 to 1. Buttons are\n"
  "                  the letters u d l r (D-pad) a (fire) x (action)\n"
  "  shot:FILE.ppm   Write a screenshot\n"
  "  gl:FILE.ppm     Write a screenshot of the new graphics, uses OpenGL\n"
  "  vr:YAW,PITCH,DISTANCE:FILE.ppm  The same for both eyes of a headset, side by\n"
  "                  side. Degrees to the right and up, millimeters between the eyes\n"
  "  size:WIDTHxHEIGHT  Size of these screenshots, before the first one\n"
  "  distance:original or distance:far  View distance of these screenshots\n"
  "  objects:3d or objects:pictures  Saucers, hulks and robot of these screenshots\n"
  "  around:black or around:rift  What vr: shows around the cockpit\n"
  "  menu:KEYS[:FILE.ppm]  Open the menu, use it with the keys u d l r (move)\n"
  "                  a (confirm) b (back) and write a screenshot. With vr: before\n"
  "                  FILE it is one of vr:0,0,64\n"
  "  ram:FILE        Write the 64 KiB RAM\n"
  "  trace:SECONDS:FILE  Run and record the executed code, see trace.hpp\n"
  "  colors:N        Fail unless the screen has at least N colors\n";

void write_ppm(Machine const& machine, std::string const& path)
{
  std::vector<uint32_t> pixels;
  machine.render(pixels);
  std::ofstream out(path, std::ios::binary);
  out << "P6 " << machine.width() << ' ' << machine.height() << " 255\n";
  for (uint32_t const pixel : pixels) {
    char const rgb[3] = {static_cast<char>(pixel), static_cast<char>(pixel >> 8),
                         static_cast<char>(pixel >> 16)};
    out.write(rgb, 3);
  }
  if (!out.flush()) {
    throw std::runtime_error("cannot write " + path);
  }
}

/** Offscreen window for the new graphics, created when it is needed */
struct GlOutput
{
  static inline int width = 1101;
  static inline int height = 816;
  GlWindow window{"koronis-headless", width, height, SDL_WINDOW_HIDDEN};
  Renderer renderer;
  Overlay overlay;
};

Settings g_settings;

GlOutput& gl_output()
{
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    throw std::runtime_error(SDL_GetError());
  }
  static GlOutput output;
  output.renderer.set_original_distance(g_settings.original_distance);
  output.renderer.set_solid_objects(g_settings.solid_objects);
  output.renderer.set_black_surroundings(g_settings.black_surroundings);
  return output;
}

/** Pictures of the size of the output, side by side */
class GlImage
{
public:
  /** Add the current framebuffer */
  void add();
  void write(std::string const& path) const;

private:
  std::vector<std::vector<char>> m_pictures;
};

void GlImage::add()
{
  auto& pixels = m_pictures.emplace_back(static_cast<size_t>(GlOutput::width) * 3 *
                                         static_cast<size_t>(GlOutput::height));
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, GlOutput::width, GlOutput::height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
}

void GlImage::write(std::string const& path) const
{
  size_t const row = static_cast<size_t>(GlOutput::width) * 3;
  std::ofstream out(path, std::ios::binary);
  out << "P6 " << static_cast<size_t>(GlOutput::width) * m_pictures.size() << ' '
      << GlOutput::height << " 255\n";
  for (size_t y = static_cast<size_t>(GlOutput::height); y-- > 0;) {
    for (auto const& pixels : m_pictures) {
      out.write(pixels.data() + y * row, static_cast<std::streamsize>(row));
    }
  }
  if (!out.flush()) {
    throw std::runtime_error("cannot write " + path);
  }
}

void write_gl_ppm(Machine const& machine, std::string const& path, Menu const* menu = nullptr)
{
  GlOutput& output = gl_output();
  std::optional<RiftView> view;
  if (machine.in_rift()) {
    view = machine.rift_frame().view;
  }
  int const width = GlOutput::width;
  int const height = GlOutput::height;
  output.renderer.draw(machine, view, machine.time(), width, height);
  if (menu) {
    output.overlay.draw(*menu, machine, width, height);
  }
  GlImage image;
  image.add();
  image.write(path);
}

/** head is YAW,PITCH,DISTANCE as in the usage */
void write_vr_ppm(Machine const& machine, std::string const& head, std::string const& path,
                  Menu const* menu = nullptr)
{
  constexpr double DEGREE = 3.14159265358979 / 180;
  double yaw = 0;
  double pitch = 0;
  double distance = 0;
  if (sscanf(head.c_str(), "%lf,%lf,%lf", &yaw, &pitch, &distance) != 3) {
    throw std::runtime_error("bad direction of the head: " + head);
  }
  GlOutput& output = gl_output();
  std::optional<RiftView> view;
  if (machine.in_rift()) {
    view = machine.rift_frame().view;
  }
  unsigned const texture = menu ? output.overlay.draw_texture(*menu, machine) : 0;
  int const width = GlOutput::width;
  int const height = GlOutput::height;
  // 90 degrees wide
  auto const eyes = vr::make_eyes(yaw * DEGREE, pitch * DEGREE, distance / 1000, 1,
                                  static_cast<double>(height) / width);
  GlImage image;
  for (auto const& eye : eyes) {
    output.renderer.draw_eye(machine, view, machine.time(), eye, width, height, texture);
    image.add();
  }
  image.write(path);
}

size_t count_colors(Machine const& machine)
{
  std::vector<uint32_t> pixels;
  machine.render(pixels);
  std::ranges::sort(pixels);
  return static_cast<size_t>(std::ranges::unique(pixels).begin() - pixels.begin());
}

void use_menu(Machine& machine, std::string const& save_dir, std::string const& arg)
{
  auto const colon = arg.find(':');
  Menu menu(SaveStates(std::filesystem::path(save_dir) / "states"), machine, g_settings);
  menu.open();
  for (char const key : arg.substr(0, colon)) {
    switch (key) {
    case 'u': menu.input(Menu::Input::UP); break;
    case 'd': menu.input(Menu::Input::DOWN); break;
    case 'l': menu.input(Menu::Input::LEFT); break;
    case 'r': menu.input(Menu::Input::RIGHT); break;
    case 'a': menu.input(Menu::Input::CONFIRM); break;
    case 'b': menu.input(Menu::Input::BACK); break;
    default: throw std::runtime_error("bad menu key");
    }
  }
  if (colon != arg.npos) {
    Menu const* const shown = menu.is_open() ? &menu : nullptr;
    std::string const path = arg.substr(colon + 1);
    if (path.starts_with("vr:")) {
      write_vr_ppm(machine, "0,0,64", path.substr(3), shown);
    } else {
      write_gl_ppm(machine, path, shown);
    }
  }
}

void execute(Machine& machine, std::string const& save_dir, std::string const& command)
{
  auto const colon = command.find(':');
  std::string const verb = command.substr(0, colon);
  std::string const arg = colon == command.npos ? "" : command.substr(colon + 1);

  if (verb == "skip-intro") {
    machine.skip_intro();
  } else if (verb == "run") {
    machine.run(std::stod(arg));
  } else if (verb == "until") {
    if (!machine.run_until(static_cast<uint16_t>(std::stoi(arg, nullptr, 16)), 60)) {
      throw std::runtime_error("address " + arg + " was not reached");
    }
  } else if (verb == "key") {
    machine.tap_key(std::stoi(arg, nullptr, 16));
  } else if (verb == "joy") {
    machine.joystick(static_cast<uint8_t>(std::stoi(arg, nullptr, 16)), 0);
  } else if (verb == "pad") {
    PadState pad;
    std::array<char, 16> buttons{};
    if (sscanf(arg.c_str(), "%f,%f,%f,%f,%15s", &pad.move_x, &pad.move_y, &pad.aim_x, &pad.aim_y,
               buttons.data()) < 4) {
      throw std::runtime_error("bad gamepad state: " + arg);
    }
    std::string const pressed = buttons.data();
    auto const has = [&](char c) { return pressed.find(c) != std::string::npos; };
    pad.up = has('u');
    pad.down = has('d');
    pad.left = has('l');
    pad.right = has('r');
    pad.fire = has('a');
    pad.action = has('x');
    machine.joystick(machine.set_pad(pad), 0);
  } else if (verb == "shot") {
    write_ppm(machine, arg);
  } else if (verb == "trace") {
    size_t used = 0;
    double const seconds = std::stod(arg, &used);
    if (used + 1 >= arg.size()) {
      throw std::runtime_error("trace needs a file name");
    }
    Trace trace;
    machine.set_trace(&trace);
    machine.run(seconds);
    machine.set_trace(nullptr);
    trace.write(arg.substr(used + 1));
  } else if (verb == "gl") {
    machine.run_frame();
    write_gl_ppm(machine, arg);
  } else if (verb == "vr") {
    auto const path = arg.find(':');
    if (path == arg.npos) {
      throw std::runtime_error("vr needs a file name");
    }
    machine.run_frame();
    write_vr_ppm(machine, arg.substr(0, path), arg.substr(path + 1));
  } else if (verb == "size") {
    if (sscanf(arg.c_str(), "%dx%d", &GlOutput::width, &GlOutput::height) != 2) {
      throw std::runtime_error("bad size: " + arg);
    }
  } else if (verb == "distance") {
    if (arg != "original" && arg != "far") {
      throw std::runtime_error("bad distance: " + arg);
    }
    g_settings.original_distance = arg == "original";
  } else if (verb == "objects") {
    if (arg != "3d" && arg != "pictures") {
      throw std::runtime_error("bad objects: " + arg);
    }
    g_settings.solid_objects = arg == "3d";
  } else if (verb == "around") {
    if (arg != "black" && arg != "rift") {
      throw std::runtime_error("bad surroundings: " + arg);
    }
    g_settings.black_surroundings = arg == "black";
  } else if (verb == "menu") {
    use_menu(machine, save_dir, arg);
  } else if (verb == "ram") {
    std::ofstream(arg, std::ios::binary)
      .write(reinterpret_cast<char const*>(machine.sys().ram), sizeof(machine.sys().ram));
  } else if (verb == "colors") {
    size_t const colors = count_colors(machine);
    if (colors < std::stoul(arg)) {
      throw std::runtime_error("only " + std::to_string(colors) + " colors on screen");
    }
  } else {
    throw std::runtime_error("unknown command " + command);
  }
}

} // namespace

int main(int argc, char** argv)
try {
  if (argc < 4) {
    fputs(USAGE, stderr);
    return EXIT_FAILURE;
  }
  Machine machine(Roms::load(argv[1]), Drive(D64(read_file(argv[2])), argv[3]), 44100);
  machine.set_verbose(true);
  machine.autostart("KORONIS RIFT+");
  for (int i = 4; i < argc; ++i) {
    execute(machine, argv[3], argv[i]);
  }
  return EXIT_SUCCESS;
} catch (std::exception const& err) {
  fprintf(stderr, "koronis-headless: %s\n", err.what());
  return EXIT_FAILURE;
}

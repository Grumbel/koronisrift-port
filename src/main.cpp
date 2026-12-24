// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "gl_window.hpp"
#include "machine.hpp"
#include "menu.hpp"
#include "overlay.hpp"
#include "renderer.hpp"
#include "vr.hpp"

namespace {

constexpr int SAMPLE_RATE = 48000;
constexpr double FRAME_TIME = 312.0 * 63.0 / C64_FREQUENCY; // PAL, ~50.12 Hz
constexpr double AUDIO_LATENCY = 0.06;
constexpr double WARP_SLICE = 0.2;
constexpr int WINDOW_WIDTH = 1101; // three times the picture of the C64
constexpr int WINDOW_HEIGHT = 816;
constexpr char PROGRAM[] = "KORONIS RIFT+";

constexpr char USAGE[] =
  "Usage: koronisrift [OPTION]... [DISK.d64]\n"
  "\n"
  "  DISK.d64          Koronis Rift disk image, default KORONISR.D64\n"
  "  --rom-dir DIR     Directory with the C64 ROMs, as shipped with VICE:\n"
  "                    basic-901226-01.bin, kernal-901227-03.bin and\n"
  "                    chargen-901225-01.bin. Default $KORONISRIFT_ROM_DIR\n"
  "  --save-dir DIR    Directory for saved games\n"
  "  --skip-intro      Go directly to the game, without crack intro and trainer\n"
  "  --original        Start with the original graphics\n"
  "  --fullscreen      Start in fullscreen\n"
  "  --vr              Use a head-mounted display with OpenXR\n"
  "  --verbose         Log disk access\n"
  "  -h, --help        Show this help\n"
  "\n"
  "Keys: Cursor keys and Ctrl are the joystick, Escape is RUN/STOP, other keys\n"
  "are typed. F2: switch between new and original graphics, Tab: fast forward,\n"
  "F9: swap joystick port, F10: menu, F11: fullscreen,\n"
  "F12: with --vr, look straight ahead\n"
  "Gamepad: left stick drives, right stick aims, A shoots, D-pad and X use the\n"
  "buttons, Start: menu, Back: like F2, press right stick: like F12\n";

struct Options
{
  std::string disk = "KORONISR.D64";
  std::string rom_dir;
  std::string save_dir;
  bool skip_intro = false;
  bool original = false;
  bool fullscreen = false;
  bool vr = false;
  bool verbose = false;
};

std::optional<Options> parse_args(int argc, char** argv)
{
  Options opts;
  if (char const* dir = SDL_getenv("KORONISRIFT_ROM_DIR")) {
    opts.rom_dir = dir;
  }
  for (int i = 1; i < argc; ++i) {
    std::string_view const arg = argv[i];
    auto const value = [&]() -> std::string {
      if (++i >= argc) {
        throw std::runtime_error("missing value for " + std::string(arg));
      }
      return argv[i];
    };
    if (arg == "-h" || arg == "--help") {
      return std::nullopt;
    } else if (arg == "--rom-dir") {
      opts.rom_dir = value();
    } else if (arg == "--save-dir") {
      opts.save_dir = value();
    } else if (arg == "--skip-intro") {
      opts.skip_intro = true;
    } else if (arg == "--original") {
      opts.original = true;
    } else if (arg == "--fullscreen") {
      opts.fullscreen = true;
    } else if (arg == "--vr") {
      opts.vr = true;
    } else if (arg == "--verbose") {
      opts.verbose = true;
    } else if (arg.starts_with('-')) {
      throw std::runtime_error("unknown option " + std::string(arg));
    } else {
      opts.disk = arg;
    }
  }
  if (opts.rom_dir.empty()) {
    throw std::runtime_error("no C64 ROMs, use --rom-dir or $KORONISRIFT_ROM_DIR");
  }
  return opts;
}

template<typename T>
T* check(T* ptr)
{
  if (!ptr) {
    throw std::runtime_error(SDL_GetError());
  }
  return ptr;
}

void check(bool ok)
{
  if (!ok) {
    throw std::runtime_error(SDL_GetError());
  }
}

struct Deleter
{
  void operator()(SDL_AudioStream* p) const { SDL_DestroyAudioStream(p); }
  void operator()(SDL_Gamepad* p) const { SDL_CloseGamepad(p); }
};

template<typename T>
using Handle = std::unique_ptr<T, Deleter>;

struct SdlQuit
{
  ~SdlQuit() { SDL_Quit(); }
};

/** C64 key for an SDL key, 0 if there is none */
int translate_key(SDL_Keycode key)
{
  switch (key) {
    case SDLK_ESCAPE: return C64_KEY_STOP;
    case SDLK_RETURN: return C64_KEY_RETURN;
    case SDLK_BACKSPACE: return C64_KEY_DEL;
    case SDLK_HOME: return C64_KEY_HOME;
    case SDLK_F1: return C64_KEY_F1;
    case SDLK_F3: return C64_KEY_F3;
    case SDLK_F5: return C64_KEY_F5;
    case SDLK_F7: return C64_KEY_F7;
    default: break;
  }
  if (key >= SDLK_A && key <= SDLK_Z) {
    return static_cast<int>(key - SDLK_A) + 'A';
  }
  if ((key >= SDLK_0 && key <= SDLK_9) ||
      std::string_view(" +-*/=.,:;@").find(static_cast<char>(key)) != std::string_view::npos) {
    return key < 0x80 ? static_cast<int>(key) : 0;
  }
  return 0;
}

uint8_t joystick_bit(SDL_Keycode key)
{
  switch (key) {
    case SDLK_UP: return C64_JOYSTICK_UP;
    case SDLK_DOWN: return C64_JOYSTICK_DOWN;
    case SDLK_LEFT: return C64_JOYSTICK_LEFT;
    case SDLK_RIGHT: return C64_JOYSTICK_RIGHT;
    case SDLK_LCTRL:
    case SDLK_RCTRL: return C64_JOYSTICK_BTN;
    default: return 0;
  }
}

/** Stick as a vector with length 0 to 1, without the inaccuracy around the center */
std::pair<float, float> stick(SDL_Gamepad* pad, SDL_GamepadAxis x_axis, SDL_GamepadAxis y_axis)
{
  constexpr float DEADZONE = 0.2f;
  float const x = static_cast<float>(SDL_GetGamepadAxis(pad, x_axis)) / 32767.0f;
  float const y = static_cast<float>(SDL_GetGamepadAxis(pad, y_axis)) / -32767.0f;
  float const length = std::hypot(x, y);
  if (length < DEADZONE) {
    return {0.0f, 0.0f};
  }
  float const scale = std::min((length - DEADZONE) / (0.95f - DEADZONE), 1.0f) / length;
  return {x * scale, y * scale};
}

PadState gamepad_state(SDL_Gamepad* pad)
{
  PadState state;
  constexpr int TRIGGER = 8000;
  auto const button = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(pad, b); };
  std::tie(state.move_x, state.move_y) =
    stick(pad, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY);
  std::tie(state.aim_x, state.aim_y) =
    stick(pad, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY);
  state.up = button(SDL_GAMEPAD_BUTTON_DPAD_UP);
  state.down = button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
  state.left = button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
  state.right = button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
  state.fire = button(SDL_GAMEPAD_BUTTON_SOUTH) || button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) ||
               SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER;
  state.action = button(SDL_GAMEPAD_BUTTON_WEST);
  return state;
}

std::optional<Menu::Input> menu_input(SDL_Keycode key)
{
  switch (key) {
    case SDLK_UP: return Menu::Input::UP;
    case SDLK_DOWN: return Menu::Input::DOWN;
    case SDLK_LEFT: return Menu::Input::LEFT;
    case SDLK_RIGHT: return Menu::Input::RIGHT;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE:
    case SDLK_LCTRL:
    case SDLK_RCTRL: return Menu::Input::CONFIRM;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE: return Menu::Input::BACK;
    default: return std::nullopt;
  }
}

std::optional<Menu::Input> menu_input(SDL_GamepadButton button)
{
  switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Menu::Input::UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Menu::Input::DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Menu::Input::LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Menu::Input::RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH: return Menu::Input::CONFIRM;
    case SDL_GAMEPAD_BUTTON_EAST: return Menu::Input::BACK;
    default: return std::nullopt;
  }
}

constexpr std::string_view ORIGINAL_DISTANCE = "original_distance=1";
constexpr std::string_view SOLID_OBJECTS = "solid_objects=1";
constexpr std::string_view BLACK_SURROUNDINGS = "black_surroundings=1";

Settings load_settings(std::filesystem::path const& path)
{
  Settings settings;
  std::ifstream in(path);
  for (std::string line; std::getline(in, line);) {
    if (line == ORIGINAL_DISTANCE) {
      settings.original_distance = true;
    } else if (line == SOLID_OBJECTS) {
      settings.solid_objects = true;
    } else if (line == BLACK_SURROUNDINGS) {
      settings.black_surroundings = true;
    }
  }
  return settings;
}

void save_settings(std::filesystem::path const& path, Settings const& settings)
{
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path);
  out << (settings.original_distance ? ORIGINAL_DISTANCE : "original_distance=0") << '\n'
      << (settings.solid_objects ? SOLID_OBJECTS : "solid_objects=0") << '\n'
      << (settings.black_surroundings ? BLACK_SURROUNDINGS : "black_surroundings=0") << '\n';
  if (!out.flush()) {
    SDL_Log("Cannot write %s", path.c_str());
  }
}

class App
{
public:
  explicit App(Options const& opts);
  void run();

private:
  App(Options const& opts, std::filesystem::path const& save_dir);
  void handle_event(SDL_Event const& event);
  void handle_menu_event(SDL_Event const& event);
  void open_menu();
  void after_menu();
  void update(double elapsed);
  void draw(double elapsed);
  bool draw_vr(std::optional<RiftView> const& view, int width, int height);
  void queue_audio(float const* samples, int count);
  double queued_audio() const;

  bool m_quit = false;
  bool m_warp = false;
  bool m_port2 = false;
  bool m_original;
  uint8_t m_keys = 0;
  double m_pending = 0;

  Handle<SDL_AudioStream> m_audio;
  std::filesystem::path m_settings_path;
  Settings m_settings;
  Machine m_machine;
  Menu m_menu;
  std::vector<int> m_c64_keys; // held down
  bool m_pad_blocked = false;  // until everything was released after the menu
  bool m_stick_moved = false;  // in the menu
  GlWindow m_window;
  Renderer m_renderer;
  Overlay m_overlay;
  std::unique_ptr<VrSession> m_vr; // needs the window
  RiftMotion m_motion;
  double m_clock = 0; // emulated time as shown
  std::vector<Handle<SDL_Gamepad>> m_gamepads;
};

std::string default_save_dir()
{
  char* path = check(SDL_GetPrefPath("", "koronisrift"));
  std::string result = path;
  SDL_free(path);
  return result;
}

App::App(Options const& opts)
  : App(opts, opts.save_dir.empty() ? default_save_dir() : opts.save_dir)
{}

App::App(Options const& opts, std::filesystem::path const& save_dir)
  : m_original(opts.original),
    m_settings_path(save_dir / "settings.txt"),
    m_settings(load_settings(m_settings_path)),
    m_machine(Roms::load(opts.rom_dir), Drive(D64(read_file(opts.disk)), save_dir), SAMPLE_RATE,
              [this](float const* s, int n) { queue_audio(s, n); }),
    m_menu(SaveStates(save_dir / "states"), m_machine, m_settings, opts.vr),
    m_window("Koronis Rift", WINDOW_WIDTH, WINDOW_HEIGHT,
             SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
               (opts.fullscreen ? SDL_WINDOW_FULLSCREEN : 0),
             !opts.vr) // the headset has its own, for mirror()
{
  m_machine.set_verbose(opts.verbose);

  if (opts.vr) {
    m_vr = std::make_unique<VrSession>();
    SDL_Log("OpenXR: %s", m_vr->description().c_str());
    SDL_GL_SetSwapInterval(0); // the headset sets the pace
  } else if (!SDL_GL_SetSwapInterval(-1)) { // adaptive
    SDL_GL_SetSwapInterval(1);
  }

  // No sound before this point, the boot process runs at full speed
  m_machine.autostart(PROGRAM);
  if (opts.skip_intro) {
    m_machine.skip_intro();
  }

  SDL_AudioSpec const spec{SDL_AUDIO_F32, 1, SAMPLE_RATE};
  m_audio.reset(
    SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr));
  if (m_audio) {
    SDL_ResumeAudioStreamDevice(m_audio.get());
  } else {
    SDL_Log("No sound: %s", SDL_GetError());
  }
}

void App::queue_audio(float const* samples, int count)
{
  if (m_audio && !m_warp) {
    SDL_PutAudioStreamData(m_audio.get(), samples, count * static_cast<int>(sizeof(float)));
  }
}

double App::queued_audio() const
{
  return static_cast<double>(SDL_GetAudioStreamQueued(m_audio.get())) / sizeof(float) /
         SAMPLE_RATE;
}

void App::open_menu()
{
  // Nobody tells the game later that these were released
  for (int const key : std::exchange(m_c64_keys, {})) {
    m_machine.key_up(key);
  }
  m_keys = 0;
  m_warp = false;
  m_stick_moved = false;
  m_menu.open();
}

void App::after_menu()
{
  if (m_menu.take_loaded()) {
    m_motion.reset();
    m_clock = m_machine.time();
    if (m_audio) {
      SDL_ClearAudioStream(m_audio.get());
    }
  }
  if (!m_menu.is_open()) {
    m_pad_blocked = true;
    save_settings(m_settings_path, m_settings);
  }
}

void App::handle_menu_event(SDL_Event const& event)
{
  constexpr int STICK_ON = 20000;
  constexpr int STICK_OFF = 10000;

  std::optional<Menu::Input> input;
  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.key == SDLK_F10 && !event.key.repeat) {
      m_menu.close();
    }
    input = menu_input(event.key.key);
    if (event.key.repeat && (input == Menu::Input::CONFIRM || input == Menu::Input::BACK)) {
      input.reset();
    }
  } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
    if (event.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
      m_menu.close();
    }
    input = menu_input(static_cast<SDL_GamepadButton>(event.gbutton.button));
  } else if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION &&
             event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
    int const value = event.gaxis.value;
    if (!m_stick_moved && std::abs(value) > STICK_ON) {
      m_stick_moved = true;
      input = value > 0 ? Menu::Input::DOWN : Menu::Input::UP;
    } else if (std::abs(value) < STICK_OFF) {
      m_stick_moved = false;
    }
  }
  if (input) {
    m_menu.input(*input);
  }
  after_menu();
}

void App::handle_event(SDL_Event const& event)
{
  bool const toggles_fullscreen =
    event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F11;
  bool const recenters =
    (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F12 && !event.key.repeat) ||
    (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
     event.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK);
  if (m_vr && recenters) {
    m_vr->recenter();
    return;
  }
  if (m_menu.is_open() && !toggles_fullscreen &&
      (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
       event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
       event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION)) {
    handle_menu_event(event);
    return;
  }

  switch (event.type) {
    case SDL_EVENT_QUIT:
      m_quit = true;
      break;

    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
      if (event.key.repeat) {
        break;
      }
      bool const down = event.key.down;
      SDL_Keycode const key = event.key.key;
      if (key == SDLK_TAB) {
        m_warp = down;
      } else if (key == SDLK_F2) {
        m_original ^= down;
      } else if (key == SDLK_F9) {
        m_port2 ^= down;
      } else if (key == SDLK_F10) {
        if (down) {
          open_menu();
        }
      } else if (key == SDLK_F11) {
        if (down) {
          bool const full = SDL_GetWindowFlags(m_window.get()) & SDL_WINDOW_FULLSCREEN;
          SDL_SetWindowFullscreen(m_window.get(), !full);
        }
      } else if (uint8_t const bit = joystick_bit(key)) {
        m_keys = static_cast<uint8_t>(down ? m_keys | bit : m_keys & ~bit);
        if (bit != C64_JOYSTICK_BTN) {
          m_machine.release_pad();
        }
      } else if (int const c64_key = translate_key(key)) {
        std::erase(m_c64_keys, c64_key);
        if (down) {
          m_c64_keys.push_back(c64_key);
          m_machine.key_down(c64_key);
        } else {
          m_machine.key_up(c64_key);
        }
      }
      break;
    }

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      if (event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
        m_original ^= event.gbutton.down;
      } else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
        if (event.gbutton.down) {
          open_menu();
        }
      }
      break;

    case SDL_EVENT_GAMEPAD_ADDED:
      if (SDL_Gamepad* const pad = SDL_OpenGamepad(event.gdevice.which)) {
        m_gamepads.emplace_back(pad);
      }
      break;

    case SDL_EVENT_GAMEPAD_REMOVED:
      std::erase_if(m_gamepads, [&](auto const& pad) {
        return SDL_GetGamepadID(pad.get()) == event.gdevice.which;
      });
      break;

    default:
      break;
  }
}

void App::update(double elapsed)
{
  if (m_menu.is_open()) {
    m_pending = 0;
    return;
  }

  // Any gamepad can be used, but not two at once
  PadState pad;
  for (auto const& gamepad : m_gamepads) {
    pad = gamepad_state(gamepad.get());
    if (!pad.idle()) {
      break;
    }
  }
  if (m_pad_blocked) {
    m_pad_blocked = !pad.idle();
    pad = PadState{};
  }
  uint8_t const joy = m_keys | m_machine.set_pad(pad);
  m_machine.joystick(m_port2 ? 0 : joy, m_port2 ? joy : 0);

  if (m_warp) {
    m_machine.run(WARP_SLICE);
    m_machine.run_frame();
    m_pending = 0;
  } else if (m_audio) {
    // The sound card sets the pace. The limit keeps the window alive should
    // the computer be too slow or the device stop consuming.
    for (int i = 0; i < 5 && queued_audio() < AUDIO_LATENCY; ++i) {
      m_machine.run_frame();
    }
  } else {
    m_pending = std::min(m_pending + elapsed, 0.1);
    for (; m_pending >= FRAME_TIME; m_pending -= FRAME_TIME) {
      m_machine.run_frame();
    }
  }
}

/** Returns false if the headset shows nothing */
bool App::draw_vr(std::optional<RiftView> const& view, int width, int height)
{
  auto const eyes = m_vr->begin_frame();
  m_quit |= m_vr->exit_requested();
  if (!eyes) {
    return false;
  }
  unsigned const menu = m_menu.is_open() ? m_overlay.draw_texture(m_menu, m_machine) : 0;
  for (int i = 0; i < 2; ++i) {
    m_vr->begin_eye(i);
    m_renderer.draw_eye(m_machine, view, m_clock, (*eyes)[static_cast<size_t>(i)],
                        m_vr->width(i), m_vr->height(i), menu);
    m_vr->end_eye(i);
  }
  m_vr->end_frame();
  m_vr->mirror(width, height);
  return true;
}

void App::draw(double elapsed)
{
  // The machine advances in steps of a frame, follow it smoothly
  m_clock += m_menu.is_open() ? 0 : elapsed;
  double const error = m_machine.time() - m_clock;
  m_clock += std::abs(error) > 0.1 ? error : error * 0.1;

  std::optional<RiftView> view;
  if (m_machine.in_rift()) {
    RiftView const smooth = m_motion.update(m_machine.rift_frame(), m_clock);
    if (!m_original) {
      view = smooth;
    }
  } else {
    m_motion.reset();
  }

  int width = 0;
  int height = 0;
  SDL_GetWindowSizeInPixels(m_window.get(), &width, &height);
  m_renderer.set_original_distance(m_settings.original_distance);
  m_renderer.set_solid_objects(m_settings.solid_objects);
  m_renderer.set_black_surroundings(m_settings.black_surroundings);
  if (!m_vr || !draw_vr(view, width, height)) {
    m_renderer.draw(m_machine, view, m_clock, width, height);
    if (m_menu.is_open()) {
      m_overlay.draw(m_menu, m_machine, width, height);
    }
  }
  SDL_GL_SwapWindow(m_window.get());
}

void App::run()
{
  uint64_t last = SDL_GetTicksNS();
  while (!m_quit) {
    uint64_t const start = SDL_GetTicksNS();
    double const elapsed = static_cast<double>(start - last) / 1e9;
    last = start;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      handle_event(event);
    }
    update(elapsed);
    draw(elapsed);
    // Without vsync, or while hidden, do not spin
    uint64_t const used = SDL_GetTicksNS() - start;
    constexpr uint64_t MIN_FRAME = 4'000'000;
    if (!m_warp && used < MIN_FRAME) {
      SDL_DelayNS(MIN_FRAME - used);
    }
  }
}

} // namespace

int main(int argc, char** argv)
try {
  auto const opts = parse_args(argc, argv);
  if (!opts) {
    fputs(USAGE, stdout);
    return EXIT_SUCCESS;
  }
  SDL_SetAppMetadata("Koronis Rift", "0.1.0", "koronisrift");
  if (opts->vr && !SDL_getenv("SDL_VIDEO_DRIVER") && !SDL_getenv("SDL_VIDEODRIVER")) {
    // SteamVR only supports GLX, that is X11
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
  }
  check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD));
  SdlQuit const quit;
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    SDL_Log("No sound: %s", SDL_GetError());
  }
  App(*opts).run();
  return EXIT_SUCCESS;
} catch (std::exception const& err) {
  fprintf(stderr, "koronisrift: %s\n", err.what());
  return EXIT_FAILURE;
}

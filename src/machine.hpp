// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "chips.h"
#include "drive.hpp"
#include "rift.hpp"
#include "rift_controls.hpp"
#include "trace.hpp"

struct Roms
{
  Bytes basic;
  Bytes kernal;
  Bytes chargen;

  /** Load from a directory with VICE style file names */
  static Roms load(std::filesystem::path const& dir);
};

/** A C64 running from a disk image. The KERNAL disk routines are
    intercepted and served by Drive, there is no 1541 emulation. */
class Machine
{
public:
  using AudioCallback = std::function<void(float const*, int)>;

  Machine(Roms const& roms, Drive drive, int sample_rate, AudioCallback audio = {});
  Machine(Machine const&) = delete;
  Machine& operator=(Machine const&) = delete;

  /** Boot to BASIC, then load and RUN the given program */
  void autostart(std::string_view name);

  void run(double seconds);

  /** Run until the picture is complete */
  void run_frame();

  /** Emulated seconds since the start */
  double time() const { return static_cast<double>(m_ticks) / C64_FREQUENCY; }

  /** What the visible picture of a rift shows, serial 0 if there was none yet */
  RiftFrame const& rift_frame() const { return m_rift; }

  /** The visible picture shows a rift */
  bool in_rift() const;

  /** Run until the instruction at addr in RAM is about to be executed, false
      if that does not happen within the given time */
  bool run_until(uint16_t addr, double seconds);

  void tap_key(int key);
  void key_down(int key) { c64_key_down(m_sys.get(), key); }
  void key_up(int key) { c64_key_up(m_sys.get(), key); }
  void joystick(uint8_t port1, uint8_t port2) { c64_joystick(m_sys.get(), port1, port2); }

  /** Set the gamepad, returns what it presses on the joystick */
  uint8_t set_pad(PadState const& pad) { return m_controls.set_pad(pad, m_sys->ram); }

  /** Steer with the joystick again */
  void release_pad() { m_controls.release(); }

  /** Answer the crack intro, documentation and trainer pages */
  void skip_intro();

  /** Everything needed to continue later from here, without the ROMs. It is
      only valid for the same version of the emulator. */
  Bytes save_state() const;

  /** Throws std::runtime_error and changes nothing if the data is not usable */
  void load_state(Bytes const& data);

  /** Rift of a state from its first bytes, 0 before the first one */
  static constexpr size_t STATE_HEADER_SIZE = 32;
  static std::optional<int> state_rift(Bytes const& header);

  int width() const;
  int height() const;
  /** Current picture as width * height palette indices, with the number of the
      sprite + 1 in the high nibble */
  void render_indexed(std::vector<uint8_t>& pixels) const;

  /** 16 RGBA colors */
  uint32_t const* palette() const;

  /** Current picture as width * height RGBA bytes */
  void render(std::vector<uint32_t>& pixels) const;

  c64_t const& sys() const { return *m_sys; }

  /** Start recording into trace, nullptr to stop */
  void set_trace(Trace* trace) { m_trace = trace; }

  /** Log disk access to stderr */
  void set_verbose(bool verbose) { m_verbose = verbose; }

private:
  static void on_tick(void* user_data, uint64_t pins);
  static void on_audio(float const* samples, int count, void* user_data);
  void handle_trap();
  std::string file_name() const;

  Drive m_drive;
  AudioCallback m_audio;
  std::unique_ptr<c64_t> m_sys;
  Trace* m_trace = nullptr;
  RiftControls m_controls;
  RiftFrame m_rift;
  RiftFrame m_rift_pending;
  int m_rift_number = 0; // last one loaded, 1 to 20
  uint64_t m_ticks = 0;
  uint16_t m_raster = 0;
  bool m_stop_at_frame = false;
  bool m_frame_done = false;
  double m_debt_us = 0;
  uint16_t m_trap = 0;
  int m_break = -1;
  bool m_break_hit = false;
  bool m_trapped = false;
  bool m_stopped = false;
  bool m_verbose = false;
};

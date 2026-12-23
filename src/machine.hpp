// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <functional>
#include <memory>
#include <string>

#include "chips.h"
#include "drive.hpp"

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
  void tap_key(int key);
  void key_down(int key) { c64_key_down(m_sys.get(), key); }
  void key_up(int key) { c64_key_up(m_sys.get(), key); }
  void joystick(uint8_t port1, uint8_t port2) { c64_joystick(m_sys.get(), port1, port2); }

  /** Answer the crack intro, documentation and trainer pages */
  void skip_intro();

  int width() const;
  int height() const;
  /** Current picture as width * height RGBA bytes */
  void render(std::vector<uint32_t>& pixels) const;

  c64_t const& sys() const { return *m_sys; }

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
  double m_debt_us = 0;
  uint16_t m_trap = 0;
  bool m_stopped = false;
  bool m_verbose = false;
};

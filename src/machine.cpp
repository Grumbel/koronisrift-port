// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "machine.hpp"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {

// Entry points of the KERNAL (901227-03) used by the game's disk code.
// Each is replaced by native code followed by an RTS.
enum Trap : uint16_t
{
  TRAP_TKSA = 0xedc7,
  TRAP_ACPTR = 0xee13,
  TRAP_CLOSE_SERIAL = 0xf642,
  TRAP_TALK = 0xffb4,
  TRAP_OPEN = 0xffc0,
  TRAP_CLOSE = 0xffc3,
  TRAP_LOAD = 0xffd5,
  TRAP_SAVE = 0xffd8,
};

// KERNAL zero page
constexpr uint16_t ZP_STATUS = 0x90;
constexpr uint16_t ZP_LOAD_END = 0xae;
constexpr uint16_t ZP_NAME_LEN = 0xb7;
constexpr uint16_t ZP_SECONDARY = 0xb9;
constexpr uint16_t ZP_DEVICE = 0xba;
constexpr uint16_t ZP_NAME_PTR = 0xbb;

constexpr uint8_t STATUS_EOF = 0x40;
constexpr uint8_t STATUS_TIMEOUT = 0x02;

// Longest time between two pictures of a rift
constexpr double RIFT_TIMEOUT = 0.6;

constexpr uint8_t OPCODE_RTS = 0x60;
constexpr uint8_t ERROR_FILE_NOT_FOUND = 4;
constexpr uint8_t COMMAND_CHANNEL = 15;

bool is_trap(uint16_t addr)
{
  switch (addr) {
    case TRAP_TKSA:
    case TRAP_ACPTR:
    case TRAP_CLOSE_SERIAL:
    case TRAP_TALK:
    case TRAP_OPEN:
    case TRAP_CLOSE:
    case TRAP_LOAD:
    case TRAP_SAVE:
      return true;
    default:
      return false;
  }
}

Bytes load_rom(std::filesystem::path const& path, size_t size)
{
  Bytes data = read_file(path);
  if (data.size() != size) {
    throw std::runtime_error("unexpected ROM size: " + path.string());
  }
  return data;
}

/** Write like the CPU does, but leave out the I/O chips */
void write_memory(c64_t& sys, uint16_t addr, uint8_t value)
{
  if (!sys.io_mapped || (addr & 0xf000) != 0xd000) {
    mem_wr(&sys.mem_cpu, addr, value);
  } else if (addr >= 0xd800 && addr < 0xdc00) {
    sys.color_ram[addr & 0x3ff] = value;
  }
}

} // namespace

Roms Roms::load(std::filesystem::path const& dir)
{
  return {load_rom(dir / "basic-901226-01.bin", 0x2000),
          load_rom(dir / "kernal-901227-03.bin", 0x2000),
          load_rom(dir / "chargen-901225-01.bin", 0x1000)};
}

Machine::Machine(Roms const& roms, Drive drive, int sample_rate, AudioCallback audio)
  : m_drive(std::move(drive)), m_audio(std::move(audio)), m_sys(std::make_unique<c64_t>())
{
  c64_desc_t desc{};
  desc.debug.callback.func = &Machine::on_tick;
  desc.debug.callback.user_data = this;
  desc.debug.stopped = &m_stopped;
  if (m_audio) {
    desc.audio.callback.func = &Machine::on_audio;
    desc.audio.callback.user_data = this;
  }
  desc.audio.sample_rate = sample_rate;
  desc.roms.chars = {const_cast<uint8_t*>(roms.chargen.data()), roms.chargen.size()};
  desc.roms.basic = {const_cast<uint8_t*>(roms.basic.data()), roms.basic.size()};
  desc.roms.kernal = {const_cast<uint8_t*>(roms.kernal.data()), roms.kernal.size()};
  c64_init(m_sys.get(), &desc);
}

void Machine::on_audio(float const* samples, int count, void* user_data)
{
  static_cast<Machine*>(user_data)->m_audio(samples, count);
}

void Machine::on_tick(void* user_data, uint64_t pins)
{
  auto& self = *static_cast<Machine*>(user_data);
  c64_t& sys = *self.m_sys;
  ++self.m_ticks;
  uint16_t const raster = sys.vic.rs.v_count;
  if (raster != self.m_raster) {
    self.m_raster = raster;
    if (raster == 0 && self.m_stop_at_frame) {
      self.m_frame_done = true;
      self.m_stopped = true;
    }
  }
  if (self.m_trace) {
    self.m_trace->tick(sys, pins);
  }
  if ((pins & (M6502_SYNC | M6502_RDY)) != M6502_SYNC) {
    return;
  }
  uint16_t const addr = M6502_GET_ADDR(pins);
  if (addr == RIFT_FRAME_DONE) {
    if (is_rift_code(sys.ram)) {
      self.m_rift_pending = read_rift_frame(sys);
      self.m_rift_pending.serial = self.m_rift.serial + 1;
    }
  } else if (addr == RIFT_FRAME_SHOWN) {
    if (self.m_rift_pending.serial > self.m_rift.serial && is_rift_code(sys.ram)) {
      self.m_rift = self.m_rift_pending;
      self.m_rift.time = self.time();
    }
  }
  if (addr == self.m_break) {
    self.m_break_hit = true;
    self.m_stopped = true;
    return;
  }
  // A pending interrupt replaces this instruction and returns to it later,
  // wait for that second fetch to not do things twice.
  if ((sys.cpu.irq_pip & 0x400) || (sys.cpu.nmi_pip & 0xfc00)) {
    return;
  }
  self.m_controls.on_instruction(addr, sys);
  if (addr < 0xe000 || !is_trap(addr)) {
    return;
  }
  if (!(sys.cpu_port & C64_CPUPORT_HIRAM)) { // RAM under the KERNAL
    return;
  }
  self.m_trap = addr;
  self.m_trapped = true;
  self.m_stopped = true;
}

std::string Machine::file_name() const
{
  auto const& ram = m_sys->ram;
  uint16_t const ptr = static_cast<uint16_t>(ram[ZP_NAME_PTR] | ram[ZP_NAME_PTR + 1] << 8);
  std::string name;
  for (int i = 0; i < ram[ZP_NAME_LEN]; ++i) {
    name += static_cast<char>(ram[static_cast<uint16_t>(ptr + i)]);
  }
  return name;
}

void Machine::handle_trap()
{
  auto& cpu = m_sys->cpu;
  auto& ram = m_sys->ram;
  bool ok = true;

  switch (m_trap) {
    case TRAP_OPEN: {
      std::string const name = file_name();
      ram[ZP_STATUS] = 0;
      if ((ram[ZP_SECONDARY] & 0x0f) == COMMAND_CHANNEL) {
        m_drive.command(name);
      } else {
        ok = m_drive.open(name);
      }
      if (m_verbose) {
        fprintf(stderr, "disk: open \"%s\",%d,%d: %s\n", name.c_str(), ram[ZP_DEVICE],
                ram[ZP_SECONDARY] & 0x0f, ok ? "ok" : "not found");
      }
      break;
    }

    case TRAP_ACPTR: {
      auto const result = m_drive.read();
      cpu.A = result.value;
      ram[ZP_STATUS] |= static_cast<uint8_t>((result.eof ? STATUS_EOF : 0) |
                                             (result.error ? STATUS_TIMEOUT : 0));
      break;
    }

    case TRAP_CLOSE:
      m_drive.close();
      break;

    case TRAP_LOAD: {
      // A: 0 to load, else verify, X/Y: address if the secondary address is 0
      std::string const name = file_name();
      auto const data = m_drive.load(name);
      ok = data && data->size() >= 2;
      if (ok) {
        auto addr = static_cast<uint16_t>(ram[ZP_SECONDARY] ? (*data)[0] | (*data)[1] << 8
                                                            : cpu.X | cpu.Y << 8);
        for (size_t i = 2; i < data->size(); ++i, ++addr) {
          if (cpu.A == 0) {
            write_memory(*m_sys, addr, (*data)[i]);
          }
        }
        cpu.X = ram[ZP_LOAD_END] = static_cast<uint8_t>(addr);
        cpu.Y = ram[ZP_LOAD_END + 1] = static_cast<uint8_t>(addr >> 8);
      }
      ram[ZP_STATUS] = ok ? STATUS_EOF : STATUS_TIMEOUT;
      if (m_verbose) {
        fprintf(stderr, "disk: load \"%s\",%d,%d: %s\n", name.c_str(), ram[ZP_DEVICE],
                ram[ZP_SECONDARY], ok ? "ok" : "not found");
      }
      break;
    }

    case TRAP_SAVE: {
      // A: zero page address of the start pointer, X/Y: end address
      uint16_t const start = static_cast<uint16_t>(ram[cpu.A] | ram[(cpu.A + 1) & 0xff] << 8);
      uint16_t const end = static_cast<uint16_t>(cpu.X | cpu.Y << 8);
      Bytes data{static_cast<uint8_t>(start), static_cast<uint8_t>(start >> 8)};
      for (uint16_t addr = start; addr < end; ++addr) {
        data.push_back(mem_rd(&m_sys->mem_cpu, addr));
      }
      std::string const name = file_name();
      ok = m_drive.save(name, data);
      ram[ZP_STATUS] = 0;
      if (m_verbose) {
        fprintf(stderr, "disk: save \"%s\" %04x-%04x: %s\n", name.c_str(), start, end,
                ok ? "ok" : "failed");
      }
      break;
    }

    default: // bus handshakes, nothing to do
      break;
  }

  if (ok) {
    cpu.P &= static_cast<uint8_t>(~M6502_CF);
  } else {
    cpu.P |= M6502_CF;
    cpu.A = ERROR_FILE_NOT_FOUND;
  }

  // The CPU is about to decode the byte on the data bus
  M6502_SET_DATA(m_sys->pins, OPCODE_RTS);
}

void Machine::run(double seconds)
{
  // c64_exec() only takes whole microseconds, carry over the rest. A trap ends
  // a slice early, which makes disk access slightly faster than real time.
  m_debt_us += seconds * 1'000'000;
  while (m_debt_us >= 2) {
    auto const slice = static_cast<uint32_t>(std::min(m_debt_us, 20'000.0));
    c64_exec(m_sys.get(), slice);
    m_debt_us -= slice;
    if (m_stopped) {
      m_stopped = false;
      if (m_trapped) {
        m_trapped = false;
        handle_trap();
      }
      if (m_break_hit || m_frame_done) {
        return;
      }
    }
  }
}

void Machine::run_frame()
{
  m_stop_at_frame = true;
  run(0.04); // two frames, always ends early
  m_stop_at_frame = false;
  m_frame_done = false;
  m_debt_us = 0;
}

bool Machine::in_rift() const
{
  return m_rift.serial != 0 && is_rift_code(m_sys->ram) &&
         (time() - m_rift.time < RIFT_TIMEOUT || is_rift_paused(m_sys->ram));
}

bool Machine::run_until(uint16_t addr, double seconds)
{
  m_break = addr;
  m_break_hit = false;
  run(seconds);
  bool const hit = m_break_hit;
  m_break = -1;
  m_break_hit = false;
  m_debt_us = 0;
  return hit;
}

void Machine::autostart(std::string_view name)
{
  auto prg = m_drive.load(name);
  if (!prg) {
    throw std::runtime_error("program not found on disk: " + std::string(name));
  }
  run(3.0);
  c64_quickload(m_sys.get(), {prg->data(), prg->size()});
  m_sys->ram[ZP_DEVICE] = 8;
  c64_basic_run(m_sys.get());
}

void Machine::tap_key(int key)
{
  key_down(key);
  run(0.4);
  key_up(key);
}

void Machine::skip_intro()
{
  run(14);
  tap_key(C64_KEY_SPACE); // crack intro
  run(7);
  tap_key(C64_KEY_STOP); // documentation
  run(5);
  for (int i = 0; i < 5; ++i) { // trainer questions
    tap_key('N');
    run(1);
  }
}

int Machine::width() const
{
  return c64_display_info(m_sys.get()).screen.width;
}

int Machine::height() const
{
  return c64_display_info(m_sys.get()).screen.height;
}

uint32_t const* Machine::palette() const
{
  return static_cast<uint32_t const*>(c64_display_info(m_sys.get()).palette.ptr);
}

void Machine::render_indexed(std::vector<uint8_t>& pixels) const
{
  auto const info = c64_display_info(m_sys.get());
  pixels.resize(static_cast<size_t>(info.screen.width * info.screen.height));
  for (int y = 0; y < info.screen.height; ++y) {
    uint8_t const* line =
      m_sys->fb + (info.screen.y + y) * info.frame.dim.width + info.screen.x;
    std::copy_n(line, info.screen.width, pixels.data() + y * info.screen.width);
  }
}

void Machine::render(std::vector<uint32_t>& pixels) const
{
  auto const info = c64_display_info(m_sys.get());
  auto const* palette = static_cast<uint32_t const*>(info.palette.ptr);
  pixels.resize(static_cast<size_t>(info.screen.width * info.screen.height));
  auto* out = pixels.data();
  for (int y = 0; y < info.screen.height; ++y) {
    uint8_t const* line =
      m_sys->fb + (info.screen.y + y) * info.frame.dim.width + info.screen.x;
    for (int x = 0; x < info.screen.width; ++x) {
      *out++ = palette[line[x] & 15];
    }
  }
}

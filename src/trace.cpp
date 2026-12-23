// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "trace.hpp"

#include <cstdio>
#include <stdexcept>

Trace::Trace()
  : m_count(0x30000), m_cycles(0x30000)
{}

uint32_t Trace::locate(c64_t const& sys, uint16_t addr)
{
  bool const loram = sys.cpu_port & C64_CPUPORT_LORAM;
  bool const hiram = sys.cpu_port & C64_CPUPORT_HIRAM;
  if (addr >= 0xe000) {
    return hiram ? ROM | addr : addr;
  }
  if (addr >= 0xd000) {
    return sys.io_mapped ? IO | addr : (hiram || loram) ? ROM | addr : addr;
  }
  if (addr >= 0xa000 && addr < 0xc000) {
    return hiram && loram ? ROM | addr : addr;
  }
  return addr;
}

void Trace::tick(c64_t const& sys, uint64_t pins)
{
  uint16_t const addr = M6502_GET_ADDR(pins);
  if (pins & M6502_SYNC) {
    if (pins & M6502_RDY) { // stalled by the VIC, fetch is repeated
      ++m_cycles[m_pc];
      return;
    }
    uint32_t const pc = locate(sys, addr);
    if (m_running && (pc < m_pc || pc > m_pc + 3)) {
      ++m_flow[{m_pc, pc}];
    }
    m_pc = pc;
    m_running = true;
    ++m_count[pc];
    ++m_cycles[pc];
    return;
  }
  if (!m_running) {
    return;
  }
  ++m_cycles[m_pc];
  bool const read = pins & M6502_RW;
  if (read && (pins & M6502_RDY)) {
    return;
  }
  uint32_t const where = read ? locate(sys, addr) : (addr >= 0xd000 && addr < 0xe000)
                                                      ? locate(sys, addr) & ~ROM
                                                      : addr;
  if (where >= m_pc && where <= m_pc + 3 && read) { // operand
    return;
  }
  if (addr >= 0x100 && addr < 0x200 && addr == (0x100 | sys.cpu.S)) { // stack dummy access
    return;
  }
  ++(read ? m_reads : m_writes)[{m_pc, where}];
}

void Trace::write(std::filesystem::path const& path) const
{
  FILE* out = fopen(path.c_str(), "w");
  if (!out) {
    throw std::runtime_error("cannot write " + path.string());
  }
  auto const prefix = [](uint32_t a) { return a & IO ? "i" : a & ROM ? "r" : ""; };
  auto const count = [](uint64_t n) { return static_cast<unsigned long long>(n); };
  for (uint32_t a = 0; a < m_count.size(); ++a) {
    if (m_count[a]) {
      fprintf(out, "X %s%04x %llu %llu\n", prefix(a), a & 0xffff, count(m_count[a]),
              count(m_cycles[a]));
    }
  }
  auto const dump = [&](char kind, auto const& records) {
    for (auto const& [key, n] : records) {
      fprintf(out, "%c %s%04x %s%04x %llu\n", kind, prefix(key.first), key.first & 0xffff,
              prefix(key.second), key.second & 0xffff, count(n));
    }
  };
  dump('C', m_flow);
  dump('R', m_reads);
  dump('W', m_writes);
  if (fclose(out) != 0) {
    throw std::runtime_error("cannot write " + path.string());
  }
}

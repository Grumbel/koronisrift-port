// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <utility>
#include <vector>

#include "chips.h"

/** Records which code runs, what it costs and which memory it uses */
class Trace
{
public:
  Trace();

  void tick(c64_t const& sys, uint64_t pins);

  /** Text file, one record per line:
        X ADDR COUNT CYCLES       executed instruction
        C FROM TO COUNT           JSR, JMP, branch taken, RTS and interrupts
        R|W PC ADDR COUNT         data access
      Addresses in ROM or I/O have the prefix "r" or "i". */
  void write(std::filesystem::path const& path) const;

private:
  static constexpr uint32_t ROM = 0x10000;
  static constexpr uint32_t IO = 0x20000;

  static uint32_t locate(c64_t const& sys, uint16_t addr);

  std::vector<uint64_t> m_count;
  std::vector<uint64_t> m_cycles;
  std::map<std::pair<uint32_t, uint32_t>, uint64_t> m_flow;
  std::map<std::pair<uint32_t, uint32_t>, uint64_t> m_reads;
  std::map<std::pair<uint32_t, uint32_t>, uint64_t> m_writes;
  uint32_t m_pc = 0;
  bool m_running = false;
};

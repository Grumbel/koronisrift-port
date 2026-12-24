// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// The menu of the pause, without drawing and input devices

#pragma once

#include <string>
#include <vector>

#include "savestates.hpp"

struct Settings
{
  bool original_distance = false; // see only as far as in the original
  bool solid_objects = false;     // models instead of pictures
  bool black_surroundings = false; // headset: see the rift only through the window
};

class Menu
{
public:
  enum class Input { UP, DOWN, LEFT, RIGHT, CONFIRM, BACK };
  enum class Page { MAIN, SAVE, OVERWRITE, LOAD, SYMBOLS };

  /** Settings for a headset are only shown with vr */
  Menu(SaveStates states, Machine& machine, Settings& settings, bool vr = false);

  void open();
  void close() { m_open = false; }
  bool is_open() const { return m_open; }
  void input(Input input);

  /** The machine is a different one since the last call */
  bool take_loaded();

  Page page() const { return m_page; }
  std::string title() const;
  std::vector<std::string> const& items() const { return m_items; }
  int selected() const { return m_selected; }
  std::string const& message() const { return m_message; }

private:
  void show(Page page, int selected = 0);
  void confirm();
  void back();
  void toggle();

  SaveStates m_states;
  Machine& m_machine;
  Settings& m_settings;
  bool m_vr;
  bool m_open = false;
  bool m_loaded = false;
  Page m_page = Page::MAIN;
  int m_selected = 0;
  std::vector<std::string> m_items;
  std::vector<SaveStates::Entry> m_entries; // of the pages SAVE and LOAD
  SaveStates::Entry m_overwrite;
  std::string m_message;
};

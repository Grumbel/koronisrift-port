// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "menu.hpp"

#include <exception>
#include <utility>

namespace {

enum MainItem { RESUME, SAVE, LOAD, DISTANCE, OBJECTS, SYMBOLS, SURROUNDINGS };

} // namespace

Menu::Menu(SaveStates states, Machine& machine, Settings& settings, bool vr)
  : m_states(std::move(states)), m_machine(machine), m_settings(settings), m_vr(vr)
{}

void Menu::open()
{
  m_open = true;
  m_message.clear();
  show(Page::MAIN);
}

bool Menu::take_loaded()
{
  return std::exchange(m_loaded, false);
}

std::string Menu::title() const
{
  switch (m_page) {
  case Page::MAIN: return "PAUSE";
  case Page::SAVE: return "SAVE";
  case Page::OVERWRITE: return m_overwrite.label;
  case Page::LOAD: return "LOAD";
  case Page::SYMBOLS: return "SYMBOLS";
  }
  return {};
}

void Menu::show(Page page, int selected)
{
  m_page = page;
  m_selected = selected;
  m_items.clear();
  switch (page) {
  case Page::MAIN:
    m_items = {"Resume", "Save...", "Load...",
               std::string("View distance: ") +
                 (m_settings.original_distance ? "Original" : "Far"),
               std::string("Objects: ") + (m_settings.solid_objects ? "3D" : "Pictures"),
               "Symbols..."};
    if (m_vr) {
      m_items.push_back(std::string("Around cockpit: ") +
                        (m_settings.black_surroundings ? "Black" : "Rift"));
    }
    break;
  case Page::SAVE:
  case Page::LOAD:
    m_entries = m_states.list();
    if (page == Page::SAVE) {
      m_items.push_back("New savegame");
    }
    for (auto const& entry : m_entries) {
      m_items.push_back(entry.label);
    }
    if (m_items.empty()) {
      m_message = "There are no savegames";
    }
    break;
  case Page::OVERWRITE:
    m_items = {"Keep", "Overwrite"};
    break;
  case Page::SYMBOLS:
    break;
  }
}

void Menu::input(Input input)
{
  if (!m_open) {
    return;
  }
  m_message.clear();
  int const count = static_cast<int>(m_items.size());
  switch (input) {
  case Input::UP:
  case Input::DOWN:
    if (count > 0) {
      m_selected = (m_selected + (input == Input::DOWN ? 1 : count - 1)) % count;
    }
    break;
  case Input::LEFT:
  case Input::RIGHT:
    if (m_page == Page::MAIN) {
      toggle();
    }
    break;
  case Input::CONFIRM:
    confirm();
    break;
  case Input::BACK:
    back();
    break;
  }
}

/** Change the selected item of the main page, if it is a setting */
void Menu::toggle()
{
  bool* setting = nullptr;
  switch (m_selected) {
  case DISTANCE: setting = &m_settings.original_distance; break;
  case OBJECTS: setting = &m_settings.solid_objects; break;
  case SURROUNDINGS: setting = &m_settings.black_surroundings; break;
  default: return;
  }
  *setting = !*setting;
  show(Page::MAIN, m_selected);
}

void Menu::back()
{
  switch (m_page) {
  case Page::MAIN: close(); break;
  case Page::SAVE: show(Page::MAIN, SAVE); break;
  case Page::OVERWRITE: show(Page::SAVE); break;
  case Page::LOAD: show(Page::MAIN, LOAD); break;
  case Page::SYMBOLS: show(Page::MAIN, SYMBOLS); break;
  }
}

void Menu::confirm()
{
  auto const index = static_cast<size_t>(m_selected);
  try {
    switch (m_page) {
    case Page::MAIN:
      switch (m_selected) {
      case RESUME: close(); break;
      case SAVE: show(Page::SAVE); break;
      case LOAD: show(Page::LOAD); break;
      case DISTANCE:
      case OBJECTS:
      case SURROUNDINGS: toggle(); break;
      case SYMBOLS: show(Page::SYMBOLS); break;
      default: break;
      }
      break;

    case Page::SAVE:
      if (index == 0) {
        m_states.create(m_machine);
        show(Page::MAIN);
        m_message = "Saved";
      } else {
        m_overwrite = m_entries.at(index - 1);
        show(Page::OVERWRITE);
      }
      break;

    case Page::OVERWRITE:
      if (index == 0) {
        back();
      } else {
        m_states.overwrite(m_overwrite.path, m_machine);
        show(Page::MAIN);
        m_message = "Saved";
      }
      break;

    case Page::LOAD:
      if (index < m_entries.size()) {
        m_states.load(m_entries[index].path, m_machine);
        m_loaded = true;
        close();
      }
      break;

    case Page::SYMBOLS:
      back();
      break;
    }
  } catch (std::exception const& err) {
    m_message = err.what();
  }
}

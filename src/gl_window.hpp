// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <SDL3/SDL.h>

/** SDL window with an OpenGL 3.3 context */
class GlWindow
{
public:
  /** A window with antialiasing can not be the target of a scaled copy */
  GlWindow(char const* title, int width, int height, SDL_WindowFlags flags,
           bool antialias = true);
  ~GlWindow();
  GlWindow(GlWindow const&) = delete;
  GlWindow& operator=(GlWindow const&) = delete;

  SDL_Window* get() const { return m_window; }

private:
  SDL_Window* m_window = nullptr;
  SDL_GLContext m_context = nullptr;
};

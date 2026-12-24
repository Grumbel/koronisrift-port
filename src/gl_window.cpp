// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "gl_window.hpp"

#include <stdexcept>
#include <string>

GlWindow::GlWindow(char const* title, int width, int height, SDL_WindowFlags flags,
                   bool antialias)
{
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  // Try with antialiasing first, not every driver has it
  for (int const samples : {4, 0}) {
    if (samples && !antialias) {
      continue;
    }
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, samples ? 1 : 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, samples);
    m_window = SDL_CreateWindow(title, width, height, flags | SDL_WINDOW_OPENGL);
    m_context = m_window ? SDL_GL_CreateContext(m_window) : nullptr;
    if (m_context) {
      return;
    }
    if (m_window) {
      SDL_DestroyWindow(m_window);
      m_window = nullptr;
    }
  }
  throw std::runtime_error("cannot create an OpenGL 3.3 window: " + std::string(SDL_GetError()));
}

GlWindow::~GlWindow()
{
  SDL_GL_DestroyContext(m_context);
  SDL_DestroyWindow(m_window);
}

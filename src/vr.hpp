// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <memory>
#include <optional>
#include <string>

#include "vr_math.hpp"

/** Shows pictures on a head-mounted display with OpenXR. Needs the current
    OpenGL context for its whole life. */
class VrSession
{
public:
  /** Throws std::runtime_error if there is no headset or runtime */
  VrSession();
  ~VrSession();
  VrSession(VrSession const&) = delete;
  VrSession& operator=(VrSession const&) = delete;

  /** Runtime, headset and size of the pictures */
  std::string const& description() const;

  /** Wait until it is time for the next picture. If there is a result, draw both
      eyes and call end_frame(), otherwise the headset shows nothing. */
  std::optional<vr::Eyes> begin_frame();
  void begin_eye(int eye); // binds a framebuffer
  void end_eye(int eye);
  void end_frame();

  int width(int eye) const;
  int height(int eye) const;

  /** Copy the middle of the left eye's picture to a window of the given size,
      which must not have multisampling */
  void mirror(int width, int height);

  /** The current place and direction of the head becomes the seat */
  void recenter();

  /** The runtime wants the program to end */
  bool exit_requested() const;

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};

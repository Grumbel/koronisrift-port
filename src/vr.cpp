// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "vr.hpp"

#include <stdexcept>

#ifdef KORONIS_OPENXR

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <vector>

#include <dlfcn.h>

#include <epoxy/gl.h>
#include <epoxy/egl.h>
#include <epoxy/glx.h>

#define XR_USE_PLATFORM_XLIB
#define XR_USE_PLATFORM_EGL
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace {

constexpr int SAMPLES = 4;
constexpr auto STEREO = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

/** SteamVR needs these libraries but does not know where NixOS has them. It
    finds them by name if they are already loaded, the package has them in the
    RUNPATH of this program. Without libuuid there is no runtime, without the
    Vulkan loader xrCreateInstance() fails. Other systems do not need this. */
void preload_libraries()
{
  for (char const* name : {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"}) {
    dlopen(name, RTLD_NOW | RTLD_GLOBAL);
  }
}

std::optional<XrGraphicsBindingOpenGLXlibKHR> glx_binding()
{
  XrGraphicsBindingOpenGLXlibKHR binding{};
  binding.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR;
  binding.glxContext = glXGetCurrentContext();
  if (!binding.glxContext) {
    return std::nullopt;
  }
  binding.xDisplay = glXGetCurrentDisplay();
  binding.glxDrawable = glXGetCurrentDrawable();
  int id = 0;
  int screen = 0;
  glXQueryContext(binding.xDisplay, binding.glxContext, GLX_FBCONFIG_ID, &id);
  glXQueryContext(binding.xDisplay, binding.glxContext, GLX_SCREEN, &screen);
  int const attributes[] = {GLX_FBCONFIG_ID, id, None};
  int count = 0;
  if (GLXFBConfig* const configs =
        glXChooseFBConfig(binding.xDisplay, screen, attributes, &count)) {
    if (count > 0) {
      int visual = 0;
      binding.glxFBConfig = configs[0];
      glXGetFBConfigAttrib(binding.xDisplay, configs[0], GLX_VISUAL_ID, &visual);
      binding.visualid = static_cast<uint32_t>(visual);
    }
    XFree(configs);
  }
  return binding;
}

std::optional<XrGraphicsBindingEGLMNDX> egl_binding()
{
  XrGraphicsBindingEGLMNDX binding{};
  binding.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX;
  binding.context = eglGetCurrentContext();
  if (binding.context == EGL_NO_CONTEXT) {
    return std::nullopt;
  }
  binding.display = eglGetCurrentDisplay();
  binding.getProcAddress = reinterpret_cast<PFN_xrEglGetProcAddressMNDX>(eglGetProcAddress);
  EGLint id = 0;
  EGLint count = 0;
  eglQueryContext(binding.display, binding.context, EGL_CONFIG_ID, &id);
  EGLint const attributes[] = {EGL_CONFIG_ID, id, EGL_NONE};
  eglChooseConfig(binding.display, attributes, &binding.config, 1, &count);
  return binding;
}

vr::Matrix to_matrix(XrPosef const& pose)
{
  auto const& q = pose.orientation;
  auto const& p = pose.position;
  return vr::pose(q.x, q.y, q.z, q.w, {p.x, p.y, p.z});
}

} // namespace

struct VrSession::Impl
{
  /** Drawn with multisampling, resolved to a texture and copied to the swapchain,
      as the formats have to be the same for resolving */
  struct Target
  {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageOpenGLKHR> images;
    int width = 0;
    int height = 0;
    GLuint draw_buffer = 0;
    GLuint resolved_buffer = 0;
    GLuint swapchain_buffer = 0;
    GLuint resolved = 0;                   // texture
    std::array<GLuint, 2> renderbuffers{}; // color, depth
  };

  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  XrSession session = XR_NULL_HANDLE;
  XrSpace space = XR_NULL_HANDLE;
  XrEnvironmentBlendMode blend_mode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  std::string description;
  bool running = false;
  bool exit_requested = false;
  bool recenter = false;
  XrTime display_time = 0;
  std::array<XrView, 2> views{};
  std::array<Target, 2> targets{};
  vr::Matrix seat = vr::pose(0, 0, 0, 1, {0, 0, 0}); // in the space of the runtime

  Impl() = default;
  Impl(Impl const&) = delete;
  Impl& operator=(Impl const&) = delete;
  ~Impl();

  void check(XrResult result, std::string const& what) const;
  void create_instance(bool egl);
  void create_target(Target& target, XrViewConfigurationView const& config, int64_t format);
  void init();
  void poll();
  void end(bool show);
};

VrSession::Impl::~Impl()
{
  for (Target& target : targets) {
    glDeleteFramebuffers(1, &target.draw_buffer);
    glDeleteFramebuffers(1, &target.resolved_buffer);
    glDeleteFramebuffers(1, &target.swapchain_buffer);
    glDeleteTextures(1, &target.resolved);
    glDeleteRenderbuffers(2, target.renderbuffers.data());
  }
  // This also destroys what belongs to them
  if (session != XR_NULL_HANDLE) {
    xrDestroySession(session);
  }
  if (instance != XR_NULL_HANDLE) {
    xrDestroyInstance(instance);
  }
}

void VrSession::Impl::check(XrResult result, std::string const& what) const
{
  if (XR_SUCCEEDED(result)) {
    return;
  }
  char name[XR_MAX_RESULT_STRING_SIZE] = {};
  if (instance == XR_NULL_HANDLE || XR_FAILED(xrResultToString(instance, result, name))) {
    snprintf(name, sizeof(name), "error %d", static_cast<int>(result));
  }
  throw std::runtime_error("OpenXR: " + what + ": " + name);
}

void VrSession::Impl::create_instance(bool egl)
{
  uint32_t count = 0;
  if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr))) {
    throw std::runtime_error("OpenXR: no runtime found, start SteamVR, Monado or WiVRn, or set "
                             "$XR_RUNTIME_JSON");
  }
  std::vector<XrExtensionProperties> available(count, {XR_TYPE_EXTENSION_PROPERTIES, nullptr, {}, 0});
  check(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, available.data()),
        "cannot list extensions");

  std::vector<char const*> extensions = {XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
  if (egl) {
    extensions.push_back(XR_MNDX_EGL_ENABLE_EXTENSION_NAME);
  }
  for (std::string_view const name : extensions) {
    if (std::ranges::none_of(available, [&](auto const& e) { return name == e.extensionName; })) {
      throw std::runtime_error("OpenXR: the runtime does not support " + std::string(name) +
                               (egl ? ", try SDL_VIDEO_DRIVER=x11" : ""));
    }
  }

  XrInstanceCreateInfo info{};
  info.type = XR_TYPE_INSTANCE_CREATE_INFO;
  // SteamVR makes a key from this, so no special characters
  snprintf(info.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "Koronis Rift");
  info.applicationInfo.applicationVersion = 1;
  info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
  info.enabledExtensionNames = extensions.data();
  XrResult const result = xrCreateInstance(&info, &instance);
  if (XR_FAILED(result)) {
    instance = XR_NULL_HANDLE;
  }
  check(result, "cannot connect to the runtime, is it running? Start SteamVR from Steam first, its "
                "log is logs/xrclient_koronisrift.txt there");
}

void VrSession::Impl::create_target(Target& target, XrViewConfigurationView const& config,
                                    int64_t format)
{
  XrSwapchainCreateInfo info{};
  info.type = XR_TYPE_SWAPCHAIN_CREATE_INFO;
  info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
  info.format = format;
  info.sampleCount = 1;
  info.width = config.recommendedImageRectWidth;
  info.height = config.recommendedImageRectHeight;
  info.faceCount = 1;
  info.arraySize = 1;
  info.mipCount = 1;
  check(xrCreateSwapchain(session, &info, &target.swapchain), "cannot create a swapchain");
  uint32_t count = 0;
  check(xrEnumerateSwapchainImages(target.swapchain, 0, &count, nullptr), "no swapchain images");
  target.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR, nullptr, 0});
  check(xrEnumerateSwapchainImages(
          target.swapchain, count, &count,
          reinterpret_cast<XrSwapchainImageBaseHeader*>(target.images.data())),
        "no swapchain images");
  target.width = static_cast<int>(info.width);
  target.height = static_cast<int>(info.height);

  glGenTextures(1, &target.resolved);
  glBindTexture(GL_TEXTURE_2D, target.resolved);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, target.width, target.height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glGenFramebuffers(1, &target.resolved_buffer);
  glBindFramebuffer(GL_FRAMEBUFFER, target.resolved_buffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.resolved, 0);
  glGenFramebuffers(1, &target.swapchain_buffer);

  int max_samples = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
  int const samples = std::min(SAMPLES, max_samples);
  glGenRenderbuffers(2, target.renderbuffers.data());
  glGenFramebuffers(1, &target.draw_buffer);
  glBindFramebuffer(GL_FRAMEBUFFER, target.draw_buffer);
  auto const attach = [&](GLuint buffer, GLenum internal_format, GLenum attachment) {
    glBindRenderbuffer(GL_RENDERBUFFER, buffer);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, internal_format, target.width,
                                     target.height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, buffer);
  };
  attach(target.renderbuffers[0], GL_RGBA8, GL_COLOR_ATTACHMENT0);
  attach(target.renderbuffers[1], GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT);
  bool const ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!ok) {
    throw std::runtime_error("cannot create the framebuffer of an eye");
  }
}

void VrSession::Impl::init()
{
  preload_libraries();
  auto const glx = glx_binding();
  auto const egl = glx ? std::nullopt : egl_binding();
  if (!glx && !egl) {
    throw std::runtime_error("OpenXR: the window uses neither GLX nor EGL");
  }
  create_instance(egl.has_value());
  XrInstanceProperties runtime{};
  runtime.type = XR_TYPE_INSTANCE_PROPERTIES;
  check(xrGetInstanceProperties(instance, &runtime), "no runtime properties");

  XrSystemGetInfo system_info{};
  system_info.type = XR_TYPE_SYSTEM_GET_INFO;
  system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  check(xrGetSystem(instance, &system_info, &system),
        std::string("no headset found by ") + runtime.runtimeName);
  XrSystemProperties headset{};
  headset.type = XR_TYPE_SYSTEM_PROPERTIES;
  check(xrGetSystemProperties(instance, system, &headset), "no headset properties");

  // It is an error to create a session without asking for this
  PFN_xrGetOpenGLGraphicsRequirementsKHR get_requirements = nullptr;
  check(xrGetInstanceProcAddr(instance, "xrGetOpenGLGraphicsRequirementsKHR",
                              reinterpret_cast<PFN_xrVoidFunction*>(&get_requirements)),
        "no OpenGL support");
  XrGraphicsRequirementsOpenGLKHR requirements{};
  requirements.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR;
  check(get_requirements(instance, system, &requirements), "no OpenGL support");

  uint32_t count = 0;
  std::array<XrViewConfigurationView, 2> configs{};
  configs.fill({XR_TYPE_VIEW_CONFIGURATION_VIEW, nullptr, 0, 0, 0, 0, 0, 0});
  check(xrEnumerateViewConfigurationViews(instance, system, STEREO, 2, &count, configs.data()),
        "the headset is not stereoscopic");
  // The first one is what the runtime prefers
  check(xrEnumerateEnvironmentBlendModes(instance, system, STEREO, 0, &count, nullptr),
        "no blend modes");
  std::vector<XrEnvironmentBlendMode> modes(count);
  check(xrEnumerateEnvironmentBlendModes(instance, system, STEREO, count, &count, modes.data()),
        "no blend modes");
  if (!modes.empty()) {
    blend_mode = modes.front();
  }

  XrSessionCreateInfo session_info{};
  session_info.type = XR_TYPE_SESSION_CREATE_INFO;
  session_info.next = glx ? static_cast<void const*>(&*glx) : static_cast<void const*>(&*egl);
  session_info.systemId = system;
  check(xrCreateSession(instance, &session_info, &session), "cannot create a session");

  XrReferenceSpaceCreateInfo space_info{};
  space_info.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO;
  space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  space_info.poseInReferenceSpace.orientation.w = 1;
  check(xrCreateReferenceSpace(session, &space_info, &space), "cannot create a space");

  check(xrEnumerateSwapchainFormats(session, 0, &count, nullptr), "no swapchain formats");
  std::vector<int64_t> formats(count);
  check(xrEnumerateSwapchainFormats(session, count, &count, formats.data()),
        "no swapchain formats");
  // Our colors are sRGB and are copied without conversion
  if (std::ranges::find(formats, GL_SRGB8_ALPHA8) == formats.end()) {
    throw std::runtime_error("OpenXR: the runtime has no sRGB format");
  }
  for (size_t i = 0; i < 2; ++i) {
    create_target(targets[i], configs[i], GL_SRGB8_ALPHA8);
  }
  description = std::string(runtime.runtimeName) + ", " + headset.systemName + ", " +
                std::to_string(targets[0].width) + "x" + std::to_string(targets[0].height) +
                " per eye, " + (glx ? "GLX" : "EGL");
}

void VrSession::Impl::poll()
{
  XrEventDataBuffer event{};
  event.type = XR_TYPE_EVENT_DATA_BUFFER;
  while (xrPollEvent(instance, &event) == XR_SUCCESS) {
    if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
      switch (reinterpret_cast<XrEventDataSessionStateChanged const&>(event).state) {
      case XR_SESSION_STATE_READY: {
        XrSessionBeginInfo info{};
        info.type = XR_TYPE_SESSION_BEGIN_INFO;
        info.primaryViewConfigurationType = STEREO;
        check(xrBeginSession(session, &info), "cannot begin the session");
        running = true;
        break;
      }
      case XR_SESSION_STATE_STOPPING:
        running = false;
        xrEndSession(session);
        break;
      case XR_SESSION_STATE_EXITING:
      case XR_SESSION_STATE_LOSS_PENDING:
        running = false;
        exit_requested = true;
        break;
      default:
        break;
      }
    } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
      running = false;
      exit_requested = true;
    }
    event = {};
    event.type = XR_TYPE_EVENT_DATA_BUFFER;
  }
}

void VrSession::Impl::end(bool show)
{
  std::array<XrCompositionLayerProjectionView, 2> layer_views{};
  for (size_t i = 0; i < 2; ++i) {
    layer_views[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    layer_views[i].pose = views[i].pose;
    layer_views[i].fov = views[i].fov;
    layer_views[i].subImage.swapchain = targets[i].swapchain;
    layer_views[i].subImage.imageRect.extent = {targets[i].width, targets[i].height};
  }
  XrCompositionLayerProjection layer{};
  layer.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
  layer.space = space;
  layer.viewCount = 2;
  layer.views = layer_views.data();
  auto const* const layers = reinterpret_cast<XrCompositionLayerBaseHeader const*>(&layer);
  XrFrameEndInfo info{};
  info.type = XR_TYPE_FRAME_END_INFO;
  info.displayTime = display_time;
  info.environmentBlendMode = blend_mode;
  info.layerCount = show ? 1 : 0;
  info.layers = show ? &layers : nullptr;
  check(xrEndFrame(session, &info), "cannot show a frame");
}

VrSession::VrSession() : m_impl(std::make_unique<Impl>())
{
  m_impl->init();
}

VrSession::~VrSession() = default;

std::string const& VrSession::description() const
{
  return m_impl->description;
}

std::optional<vr::Eyes> VrSession::begin_frame()
{
  Impl& s = *m_impl;
  s.poll();
  if (!s.running) {
    return std::nullopt;
  }
  XrFrameWaitInfo wait_info{};
  wait_info.type = XR_TYPE_FRAME_WAIT_INFO;
  XrFrameState state{};
  state.type = XR_TYPE_FRAME_STATE;
  s.check(xrWaitFrame(s.session, &wait_info, &state), "cannot wait for a frame");
  XrFrameBeginInfo begin_info{};
  begin_info.type = XR_TYPE_FRAME_BEGIN_INFO;
  s.check(xrBeginFrame(s.session, &begin_info), "cannot begin a frame");
  s.display_time = state.predictedDisplayTime;

  XrViewLocateInfo locate_info{};
  locate_info.type = XR_TYPE_VIEW_LOCATE_INFO;
  locate_info.viewConfigurationType = STEREO;
  locate_info.displayTime = s.display_time;
  locate_info.space = s.space;
  XrViewState view_state{};
  view_state.type = XR_TYPE_VIEW_STATE;
  uint32_t count = 0;
  s.views.fill({XR_TYPE_VIEW, nullptr, {}, {}});
  if (!state.shouldRender ||
      XR_FAILED(xrLocateViews(s.session, &locate_info, &view_state, 2, &count, s.views.data())) ||
      count != 2 || !(view_state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
    s.end(false);
    return std::nullopt;
  }
  if (!(view_state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)) {
    for (XrView& view : s.views) {
      view.pose.position = {};
    }
  }

  if (s.recenter) {
    s.recenter = false;
    vr::Matrix head = to_matrix(s.views[0].pose);
    auto const& a = s.views[0].pose.position;
    auto const& b = s.views[1].pose.position;
    head[12] = (a.x + b.x) / 2;
    head[13] = (a.y + b.y) / 2;
    head[14] = (a.z + b.z) / 2;
    s.seat = vr::level_seat(head);
  }
  vr::Eyes eyes;
  for (size_t i = 0; i < 2; ++i) {
    XrFovf const& fov = s.views[i].fov;
    eyes[i] = {vr::multiply(vr::inverse(to_matrix(s.views[i].pose)), s.seat),
               std::tan(fov.angleLeft), std::tan(fov.angleRight), std::tan(fov.angleUp),
               std::tan(fov.angleDown)};
  }
  return eyes;
}

void VrSession::begin_eye(int eye)
{
  glBindFramebuffer(GL_FRAMEBUFFER, m_impl->targets[static_cast<size_t>(eye)].draw_buffer);
}

void VrSession::end_eye(int eye)
{
  Impl::Target& target = m_impl->targets[static_cast<size_t>(eye)];
  auto const copy = [&](GLuint from, GLuint to) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
    glBlitFramebuffer(0, 0, target.width, target.height, 0, 0, target.width, target.height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
  };
  glDisable(GL_SCISSOR_TEST);
  copy(target.draw_buffer, target.resolved_buffer);

  XrSwapchainImageAcquireInfo acquire_info{};
  acquire_info.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO;
  uint32_t index = 0;
  m_impl->check(xrAcquireSwapchainImage(target.swapchain, &acquire_info, &index),
                "cannot acquire an image");
  XrSwapchainImageWaitInfo wait_info{};
  wait_info.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO;
  wait_info.timeout = XR_INFINITE_DURATION;
  m_impl->check(xrWaitSwapchainImage(target.swapchain, &wait_info), "cannot wait for an image");
  glBindFramebuffer(GL_FRAMEBUFFER, target.swapchain_buffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         target.images.at(index).image, 0);
  glDisable(GL_FRAMEBUFFER_SRGB);
  copy(target.resolved_buffer, target.swapchain_buffer);
  XrSwapchainImageReleaseInfo release_info{};
  release_info.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO;
  m_impl->check(xrReleaseSwapchainImage(target.swapchain, &release_info),
                "cannot release an image");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void VrSession::end_frame()
{
  m_impl->end(true);
}

int VrSession::width(int eye) const
{
  return m_impl->targets[static_cast<size_t>(eye)].width;
}

int VrSession::height(int eye) const
{
  return m_impl->targets[static_cast<size_t>(eye)].height;
}

void VrSession::mirror(int width, int height)
{
  Impl::Target const& target = m_impl->targets[0];
  double const scale = std::max(static_cast<double>(width) / target.width,
                                static_cast<double>(height) / target.height);
  int const w = std::min(target.width, static_cast<int>(width / scale));
  int const h = std::min(target.height, static_cast<int>(height / scale));
  int const x = (target.width - w) / 2;
  int const y = (target.height - h) / 2;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, target.resolved_buffer);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glBlitFramebuffer(x, y, x + w, y + h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void VrSession::recenter()
{
  m_impl->recenter = true;
}

bool VrSession::exit_requested() const
{
  return m_impl->exit_requested;
}

#else // without OpenXR

struct VrSession::Impl
{
  std::string description;
};

VrSession::VrSession()
{
  throw std::runtime_error("this program was built without OpenXR");
}

VrSession::~VrSession() = default;
std::string const& VrSession::description() const { return m_impl->description; }
std::optional<vr::Eyes> VrSession::begin_frame() { return std::nullopt; }
void VrSession::begin_eye(int) {}
void VrSession::end_eye(int) {}
void VrSession::end_frame() {}
int VrSession::width(int) const { return 0; }
int VrSession::height(int) const { return 0; }
void VrSession::mirror(int, int) {}
void VrSession::recenter() {}
bool VrSession::exit_requested() const { return false; }

#endif

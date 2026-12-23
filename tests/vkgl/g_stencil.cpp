// vkgl has no stencil test: a draw with GL_STENCIL_TEST enabled stops by name instead of being
// drawn as if it were off. The draw that stops is a process of its own (this program again).
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

namespace {

// A draw into a framebuffer with a stencil buffer, with the test off and then `enabled`.
int draw(bool enabled) {
  EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  if (!eglInitialize(d, nullptr, nullptr)) return 9;
  const EGLint ca[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
  const EGLContext c = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
  if (!eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) return 9;
  GLuint fbo, colour, depth, vao, program = glCreateProgram();
  const char* const text[2] = {
      "#version 300 es\nvoid main() { gl_Position = vec4(0.0); }\n",
      "#version 300 es\nprecision highp float;\nout vec4 c;\nvoid main() { c = vec4(1.0); }\n"};
  const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
  for (int i = 0; i < 2; ++i) {
    const GLuint s = glCreateShader(kind[i]);
    glShaderSource(s, 1, &text[i], nullptr);
    glCompileShader(s);
    glAttachShader(program, s);
  }
  glLinkProgram(program);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(1, &colour);
  glBindRenderbuffer(GL_RENDERBUFFER, colour);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
  glGenRenderbuffers(1, &depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 4, 4);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glUseProgram(program);
  glViewport(0, 0, 4, 4);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glFinish();
  if (glGetError() != GL_NO_ERROR) return 9;
  if (enabled) glEnable(GL_STENCIL_TEST);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glFinish();
  return glGetError() == GL_NO_ERROR ? 0 : 9;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "draw") == 0) return draw(true);
  if (draw(false) != 0) {
    printf("FAIL the draws without the stencil test\n");
    return 1;
  }
  int err[2];
  if (pipe(err) != 0) return 1;
  const pid_t child = fork();
  if (child == 0) {
    dup2(err[1], 2);
    close(err[0]), close(err[1]);
    execl("/proc/self/exe", "g_stencil", "draw", static_cast<char*>(nullptr));
    _exit(9);
  }
  close(err[1]);
  std::string said;
  char buf[512];
  for (ssize_t n; (n = read(err[0], buf, sizeof buf)) > 0;) said.append(buf, size_t(n));
  close(err[0]);
  int status = 0;
  waitpid(child, &status, 0);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 3 ||
      said.find("vkgl: STOP glDrawArrays with GL_STENCIL_TEST enabled") == std::string::npos) {
    printf("FAIL the draw with the stencil test: status 0x%x, %s\n", status, said.c_str());
    return 1;
  }
  printf("PASS stencil\n");
  return 0;
}

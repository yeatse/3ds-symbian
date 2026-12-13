// Generated inputs live only in the private build directory.
struct Case {
  int id, current;
  const char *vs, *frag;
};
#include "cases.h"

void Log(const char* label, int value) {
  TPtrC8 text(reinterpret_cast<const TUint8*>(label));
  if (Record(text.Left(80), value) != value) RProcess().Kill(KErrWrite);
}

void Info(GLuint object, bool program) {
  char buf[2048] = {};
  GLsizei n = 0;
  if (program) glGetProgramInfoLog(object, sizeof(buf), &n, buf);
  else glGetShaderInfoLog(object, sizeof(buf), &n, buf);
  Log("info_bytes", n);
  for (int i = 0; i < n; i += 72) {
    char part[73] = {};
    for (int j = 0; j < 72 && i+j < n; ++j) {
      unsigned char c = buf[i+j];
      part[j] = c >= 32 && c < 127 ? c : ' ';
    }
    Log(part, i);
  }
}

TInt Batch() {
#ifdef OOT_GPU_LIMITS
  Log("limits_id", kLimitsId);
#endif
  for (auto id : {GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION}) {
    const auto* value = glGetString(id);
    if (value) Log(reinterpret_cast<const char*>(value), id);
    Log("identity_error", glGetError());
  }
  auto cap = [](GLenum id, const char* label) {
    GLint v = 0;
    glGetIntegerv(id, &v);
    const int err = glGetError();
    Log(label, err ? -err : v);
  };
  cap(GL_MAX_VERTEX_UNIFORM_VECTORS, "vs_uniform");
  cap(GL_MAX_FRAGMENT_UNIFORM_VECTORS, "fs_uniform");
  cap(GL_MAX_VARYING_VECTORS, "varyings");
  cap(GL_MAX_VERTEX_ATTRIBS, "attributes");
  cap(GL_MAX_TEXTURE_IMAGE_UNITS, "fs_textures");
  cap(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, "vs_textures");
  cap(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, "combined_textures");
  cap(GL_MAX_TEXTURE_SIZE, "tex_size");
  cap(GL_MAX_RENDERBUFFER_SIZE, "renderbuffer");
  cap(GL_MAX_CUBE_MAP_TEXTURE_SIZE, "cube_size");
  constexpr int count = sizeof(cases)/sizeof(Case);
  Log("total", count);
  int failures = 0;
  for (const auto& c : cases) {
    Log("case", c.id);
    GLuint vs = 0, frag = 0, prog = 0;
    int status = 0;
    auto compile = [&](GLenum type, const char* source, GLuint& shader) {
      shader = glCreateShader(type);
      glShaderSource(shader,1,&source,nullptr);
      glCompileShader(shader);
      GLint ok = 0;
      glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
      if (!ok) Info(shader,false);
      return ok;
    };
    if (!compile(GL_VERTEX_SHADER,c.vs,vs)) status = 1;
    else if (!compile(GL_FRAGMENT_SHADER,c.frag,frag)) status = 2;
    else {
      prog = glCreateProgram();
      glAttachShader(prog,vs);
      glAttachShader(prog,frag);
      for (int i=0;i<8;++i) {
        const char name[] = {'v',static_cast<char>('0'+i),0};
        glBindAttribLocation(prog,i,name);
      }
      glLinkProgram(prog);
      GLint ok = 0;
      glGetProgramiv(prog,GL_LINK_STATUS,&ok);
      if (!ok) {
        status = 3;
        Info(prog,true);
      }
    }
    if (const auto err = glGetError()) return Record(_L8("api_error"),err);
    if (prog) {
      glDetachShader(prog,vs);
      glDetachShader(prog,frag);
      glDeleteProgram(prog);
    }
    if (vs) glDeleteShader(vs);
    if (frag) glDeleteShader(frag);
    if (const auto err = glGetError()) return Record(_L8("release_error"),err);
    if (status) ++failures;
    Log("result",status);
  }
  Log("failures",failures);
  Log("complete",count);
#ifdef OOT_GPU_LIMITS
  // A rejected test is a measurement, not a probe failure.
  return KErrNone;
#else
  return failures ? KErrGeneral : KErrNone;
#endif
}

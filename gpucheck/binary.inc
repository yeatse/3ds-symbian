// OES_get_program_binary tokens are missing from the Belle GLES2 headers.
TInt BinaryTest(GLuint source) {
  auto renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  auto extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  if (!renderer || !extensions) return KErrGeneral;
  Record(TPtrC8(reinterpret_cast<const TUint8*>(renderer)).Left(72), 0);
  GLint count = 0;
  glGetIntegerv(GL_NUM_SHADER_BINARY_FORMATS, &count);
  Record(_L8("shader_formats"), count);
  if (count > 0 && count <= 64) {
    GLint formats[64] = {};
    glGetIntegerv(GL_SHADER_BINARY_FORMATS, formats);
    for (int i = 0; i < count; ++i) Record(_L8("shader_format"), formats[i]);
  }
  if (const GLenum err = glGetError()) return Record(_L8("query_error"), err);
  const char name[] = "GL_OES_get_program_binary";
  const auto* p = std::strstr(extensions, name);
  const bool has = p && (p == extensions || p[-1] == ' ') &&
                   (p[sizeof(name)-1] == ' ' || !p[sizeof(name)-1]);
  Record(_L8("oes_get_program_binary"), has);
  if (!has) return KErrNone;
  using Get = void (*)(GLuint, GLsizei, GLsizei*, GLenum*, void*);
  using Load = void (*)(GLuint, GLenum, const void*, GLint);
  auto get = reinterpret_cast<Get>(eglGetProcAddress("glGetProgramBinaryOES"));
  auto load = reinterpret_cast<Load>(eglGetProcAddress("glProgramBinaryOES"));
  Record(_L8("entrypoints"), !!get + !!load);
  if (!get || !load) return KErrNotSupported;
  count = 0;
  glGetIntegerv(0x87FE, &count);
  Record(_L8("program_formats"), count);
  if (count <= 0) return KErrNotSupported;
  GLint capacity = 0;
  glGetProgramiv(source, 0x8741, &capacity);
  Record(_L8("capacity"), capacity);
  if (const GLenum err = glGetError()) return err;
  if (capacity <= 0 || capacity > 1024 * 1024) return KErrOverflow;
  auto* data = User::Alloc(capacity);
  if (!data) return KErrNoMemory;
  GLsizei size = 0;
  GLenum format = 0;
  get(source, capacity, &size, &format, data);
  Record(_L8("binary_bytes"), size);
  Record(_L8("program_format"), format);
  TInt error = glGetError();
  if (!error && (size <= 0 || size > capacity)) error = KErrCorrupt;
  if (!error) {
    GLuint copy = glCreateProgram();
    load(copy, format, data, size);
    GLint linked = 0;
    glGetProgramiv(copy, GL_LINK_STATUS, &linked);
    error = glGetError();
    Record(_L8("reload_linked"), linked);
    if (!error && !linked) error = KErrGeneral;
    glDeleteProgram(copy);
  }
  User::Free(data);
  return error;
}

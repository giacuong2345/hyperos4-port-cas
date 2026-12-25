// Các phép thử dùng nhiều phần của GPU: chia ô, độ sâu, khử răng cưa, tính toán. Kết quả đúng được tính sẵn.

// Mỗi ô 20x20 bị vẽ 6 lần ở độ sâu khác nhau theo thứ tự xáo trộn, chỉ lớp gần nhất được thấy.
// Số hình đủ lớn để GPU phải chia khung thành nhiều ô nhớ như khi vẽ game.
static int testDepth(int samples, char *why) {
    const int w = 1080, h = 2340, c = 20, L = 6;
    GLuint p = prog("#version 300 es\nflat out vec3 k;void main(){int n=54*117,i=gl_InstanceID,l=i/n,g=i%n,z=(l*5+g)%6;"
        "vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1),o=vec2(g%54,g/54);k=z==0?vec3(g&255,g>>8,200)/255.:vec3(1,z,l)/9.;"
        "gl_Position=vec4((o+q)*vec2(2./54.,2./117.)-1.,float(z)/8.-.5,1);}",
        "#version 300 es\nprecision highp float;flat in vec3 k;out vec4 o;void main(){o=vec4(k,1);}");
    if (!p) { sprintf(why, "không dựng được shader"); return 0; }
    GLuint f[2], r[2], t = target(w, h);
    glGenFramebuffers(2, f); glGenRenderbuffers(2, r);
    glBindFramebuffer(GL_FRAMEBUFFER, f[0]);
    glBindRenderbuffer(GL_RENDERBUFFER, r[0]);
    if (samples) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
    else glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, r[0]);
    glBindRenderbuffer(GL_RENDERBUFFER, r[1]);
    if (samples) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
    else glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, r[1]);
    GLenum s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (s != GL_FRAMEBUFFER_COMPLETE) { sprintf(why, "vùng vẽ không hợp lệ 0x%x", s); return 0; }
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    glClearColor(0, 0, 0, 1); glClearDepthf(1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(p);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 54 * 117 * L);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f[1]);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, f[1]);
    unsigned char *px = malloc((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    long bad = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const unsigned char *q = px + ((size_t)y * w + x) * 4;
        int g = y / c * 54 + x / c;
        bad += abs(q[0] - (g & 255)) > 1 || abs(q[1] - (g >> 8)) > 1 || abs(q[2] - 200) > 1;
    }
    GLenum e = glGetError();
    sprintf(why, "sai %ld/%ld điểm ảnh, lỗi 0x%x", bad, (long)w * h, e);
    free(px); glDeleteFramebuffers(2, f); glDeleteRenderbuffers(2, r); glDeleteTextures(1, &t);
    return !bad && !e;
}

static int testCompute(char *why) {
    enum { N = 65536 };
    const char *src = "#version 310 es\nlayout(local_size_x=64)in;layout(std430,binding=0)buffer A{uint a[];};layout(std430,binding=1)buffer B{uint n;};"
        "shared uint s[64];void main(){uint i=gl_GlobalInvocationID.x,l=gl_LocalInvocationID.x;s[l]=a[i]*2654435761u;barrier();uint v=s[63u-l];"
        "for(int k=0;k<8;k++)v=v^(v>>7)^(v<<9);a[i]=v;if((v&1u)==1u)atomicAdd(n,1u);}";
    GLuint c = glCreateShader(GL_COMPUTE_SHADER), p = glCreateProgram(), b[2];
    GLint ok = 0;
    glShaderSource(c, 1, &src, 0); glCompileShader(c); glAttachShader(p, c); glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char l[150] = ""; glGetShaderInfoLog(c, 150, 0, l); sprintf(why, "không dựng được shader: %s", l); return 0; }
    uint32_t *a = malloc(N * 4), zero = 0, n = 0, bad = 0;
    for (uint32_t i = 0; i < N; i++) a[i] = i * 7 + 3;
    glGenBuffers(2, b);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, b[0]); glBufferData(GL_SHADER_STORAGE_BUFFER, N * 4, a, GL_DYNAMIC_COPY);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, b[1]); glBufferData(GL_SHADER_STORAGE_BUFFER, 4, &zero, GL_DYNAMIC_COPY);
    glUseProgram(p); glDispatchCompute(N / 64, 1, 1); glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, b[0]);
    const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N * 4, GL_MAP_READ_BIT);
    for (uint32_t i = 0; r && i < N; i++) {
        uint32_t v = a[(i & ~63u) + 63 - (i & 63)] * 2654435761u;
        for (int k = 0; k < 8; k++) v = v ^ (v >> 7) ^ (v << 9);
        bad += r[i] != v; n += v & 1;
    }
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, b[1]);
    const uint32_t *q = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 4, GL_MAP_READ_BIT);
    ok = r && q && !bad && *q == n;
    sprintf(why, "sai %u/%d số, đếm %u cần %u", bad, N, q ? *q : 0, n);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); glDeleteBuffers(2, b); free(a);
    return ok && !glGetError();
}

// Thu nhỏ dần rồi lấy lại lớp giữa, và đếm số điểm nhìn thấy.
static int testMip(char *why) {
    const int n = 256;
    unsigned char *px = malloc(n * n * 4), q[4];
    for (int i = 0; i < n * n; i++) { int v = ((i % n) ^ (i / n)) & 1 ? 200 : 100; px[i * 4] = v; px[i * 4 + 1] = 255 - v; px[i * 4 + 2] = i % n; px[i * 4 + 3] = 255; }
    GLuint t, y;
    glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, n, n, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    GLuint o = target(64, 64);
    glBindTexture(GL_TEXTURE_2D, t);
    glGenQueries(1, &y); glBeginQuery(GL_ANY_SAMPLES_PASSED, y); draw(copy2d); glEndQuery(GL_ANY_SAMPLES_PASSED);
    GLuint seen = 0; glGetQueryObjectuiv(y, GL_QUERY_RESULT, &seen);
    glReadPixels(32, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, q);
    GLenum e = glGetError();
    sprintf(why, "màu %d %d %d, thấy %u, lỗi 0x%x", q[0], q[1], q[2], seen, e);
    glDeleteTextures(1, &t); glDeleteTextures(1, &o); glDeleteQueries(1, &y); free(px);
    return abs(q[0] - 150) < 3 && abs(q[1] - 105) < 3 && abs(q[2] - 129) < 4 && seen && !e;
}

static void heavy(void) {
    char why[200] = "";
    int ok = testDepth(0, why); kq("gl_do_sau", ok, why);
    ok = testDepth(4, why); kq("gl_khu_rang_cua", ok, why);
    ok = testCompute(why); kq("gl_tinh_toan", ok, why);
    ok = testMip(why); kq("gl_thu_nho", ok, why);
}

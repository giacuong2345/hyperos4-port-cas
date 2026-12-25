// Kiểm tra driver GPU trên máy thật, chạy ngoài màn hình. Mỗi dòng "KQ <tên> ok|hong".
// Hệ thống cấp vùng ảnh (AHardwareBuffer) bằng dịch vụ đang chạy, giống hệt khi vẽ giao diện.
#define _GNU_SOURCE
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define P(...) (printf(__VA_ARGS__), fflush(stdout))
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void kq(const char *n, int ok, const char *why) { P("KQ %s %s\n", n, ok ? "ok" : "hong"); if (!ok) P("   %s\n", why); }

static PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC clientBuffer;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTexture;
static EGLDisplay dpy;

static AHardwareBuffer *alloc(int w, int h, unsigned fmt, uint64_t use) {
    AHardwareBuffer_Desc d = {.width = w, .height = h, .layers = 1, .format = fmt, .usage = use};
    AHardwareBuffer *b = NULL;
    return AHardwareBuffer_allocate(&d, &b) ? NULL : b;
}
static GLuint prog(const char *vs, const char *fs) {
    GLuint p = glCreateProgram(), s[2] = {glCreateShader(GL_VERTEX_SHADER), glCreateShader(GL_FRAGMENT_SHADER)};
    glShaderSource(s[0], 1, &vs, 0); glShaderSource(s[1], 1, &fs, 0);
    for (int i = 0; i < 2; i++) { glCompileShader(s[i]); glAttachShader(p, s[i]); }
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char l[400] = ""; glGetShaderInfoLog(s[1], 400, 0, l); P("   shader: %s\n", l); return 0; }
    return p;
}
static const char *VS = "#version 300 es\nout vec2 u;void main(){vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1);u=q;gl_Position=vec4(q*2.-1.,0,1);}";
static const char *FILL = "#version 300 es\nprecision highp float;out vec4 o;void main(){ivec2 p=ivec2(gl_FragCoord.xy);"
    "o=vec4(float(p.x&255),float(p.y&255),float((p.x^p.y)&255),255.)/255.;}";
static GLuint fill, copy2d, copyOes;

static GLuint bindBuffer(AHardwareBuffer *b, GLenum target, char *why) {
    const EGLint at[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR im = eglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, clientBuffer(b), at);
    if (im == EGL_NO_IMAGE_KHR) { sprintf(why, "không tạo được EGLImage, lỗi 0x%x", eglGetError()); return 0; }
    GLuint t;
    glGenTextures(1, &t); glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    while (glGetError()) {}
    imageTexture(target, im);
    GLenum e = glGetError();
    if (e) { sprintf(why, "không gắn được ảnh vào texture, lỗi 0x%x", e); return 0; }
    return t;
}
static GLuint target(int w, int h) {
    GLuint t, f;
    glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    glViewport(0, 0, w, h);
    return t;
}
static void draw(GLuint p) { glUseProgram(p); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }

// Vẽ vào vùng ảnh của hệ thống rồi đọc lại qua texture, so từng điểm.
static void testRgb(const char *name, int w, int h, unsigned fmt, uint64_t use, int tol) {
    char why[200] = "không cấp được vùng ảnh";
    int ok = 0;
    AHardwareBuffer *b = alloc(w, h, fmt, use);
    GLuint t = b ? bindBuffer(b, GL_TEXTURE_2D, why) : 0;
    if (t) {
        GLuint f;
        glGenFramebuffers(1, &f); glBindFramebuffer(GL_FRAMEBUFFER, f);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        glViewport(0, 0, w, h);
        GLenum s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (s != GL_FRAMEBUFFER_COMPLETE) sprintf(why, "không vẽ được vào vùng ảnh 0x%x", s);
        else {
            draw(fill); glFinish();
            target(w, h);
            glBindTexture(GL_TEXTURE_2D, t); draw(copy2d);
            unsigned char *px = malloc((size_t)w * h * 4);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            long bad = 0;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                const unsigned char *q = px + ((size_t)y * w + x) * 4;
                bad += abs(q[0] - (x & 255)) > tol || abs(q[1] - (y & 255)) > tol || abs(q[2] - ((x ^ y) & 255)) > tol;
            }
            ok = !bad && !glGetError();
            sprintf(why, "sai %ld/%ld điểm ảnh", bad, (long)w * h);
            free(px);
        }
    }
    kq(name, ok, why);
}
static void testYuv(void) {
    char why[200] = "không cấp được vùng ảnh";
    int ok = 0, w = 640, h = 480;
    AHardwareBuffer *b = alloc(w, h, AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN);
    AHardwareBuffer_Planes pl;
    if (b && !AHardwareBuffer_lockPlanes(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, 0, &pl)) {
        for (int k = 0; k < 3; k++) for (int y = 0; y < (k ? h / 2 : h); y++) for (int x = 0; x < (k ? w / 2 : w); x++)
            ((uint8_t *)pl.planes[k].data)[y * pl.planes[k].rowStride + x * pl.planes[k].pixelStride] = k ? 128 : 40 + x / 4;
        AHardwareBuffer_unlock(b, 0);
        GLuint t = bindBuffer(b, GL_TEXTURE_EXTERNAL_OES, why);
        if (t) {
            target(w, h); glBindTexture(GL_TEXTURE_EXTERNAL_OES, t); draw(copyOes);
            unsigned char *px = malloc(w * h * 4);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            int a = px[(100 * w + 40) * 4], c = px[(100 * w + 600) * 4 + 1], gray = abs(px[(200 * w + 300) * 4] - px[(200 * w + 300) * 4 + 2]);
            ok = a > 25 && a < 75 && c > 165 && gray < 6;
            sprintf(why, "màu sai: %d %d %d", a, c, gray);
            free(px);
        }
    }
    kq("gl_video", ok, why);
}
#include "heavy.h"

static void perf(void) {
    int w = 1080, h = 2340, N = 12;
    double t = now();
    GLuint p[12];
    for (int i = 0; i < N; i++) {
        char f[2000];
        sprintf(f, "#version 300 es\n// %d\nprecision highp float;in vec2 u;out vec4 o;uniform sampler2D t;float sd(vec2 q,vec2 b,float r){vec2 d=abs(q)-b+r;return length(max(d,0.))+min(max(d.x,d.y),0.)-r;}"
            "void main(){vec2 c=u-.5;float d=sd(c,vec2(.4,.3),.1);vec2 n=normalize(vec2(sd(c+vec2(.002,0),vec2(.4,.3),.1),sd(c+vec2(0,.002),vec2(.4,.3),.1))-d+1e-6);float e=smoothstep(-.08,0.,d);"
            "vec4 s=vec4(0);for(int i=-%d;i<=%d;i++)for(int j=-3;j<=3;j++){float g=exp(-float(i*i+j*j)/%d.);s+=vec4(texture(t,u-n*e*e*.05+vec2(i,j)*.003).rgb,1)*g;}vec3 a=s.rgb/s.a;"
            "float y=dot(a,vec3(.2126,.7152,.0722));o=vec4(mix(vec3(y),a,1.%d)+pow(max(dot(n,vec2(-.7)),0.),8.)*e,1);}", rand() + (int)getpid(), 2 + i % 3, 2 + i % 3, 7 + i, 1 + i % 8);
        p[i] = prog(VS, f);
        if (!p[i]) { kq("gl_kinh", 0, "không dựng được shader"); return; }
    }
    P("SO dung_shader_gl %.0f\n", (now() - t) / N);
    GLuint src = target(w, h);
    draw(fill);
    target(w, h);
    glBindTexture(GL_TEXTURE_2D, src);
    for (int i = 0; i < 10; i++) draw(p[2]);
    glFinish();
    t = now();
    for (int i = 0; i < 60; i++) { draw(p[2]); glFlush(); }
    glFinish();
    P("SO ve_kinh_gl %.2f\n", (now() - t) / 60);
    unsigned char q[4];
    glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, q);
    kq("gl_kinh", !glGetError() && q[3] == 255, "lỗi khi vẽ");
}

static const uint32_t VSP[] =
#include "vert.inc"
;
static const uint32_t FSP[] =
#include "frag.inc"
;
static void vulkan(void) {
    char why[200] = "";
#define T(x) do { VkResult r_ = (x); if (r_) { sprintf(why, "%.80s: %d", #x, r_); kq("vulkan", 0, why); return; } } while (0)
    const int w = 384, h = 384;
    VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai};
    VkInstance I; T(vkCreateInstance(&ic, 0, &I));
    uint32_t n = 1; VkPhysicalDevice pd; T(vkEnumeratePhysicalDevices(I, &n, &pd));
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp);
    P("VULKAN %s driver %u.%u\n", pp.deviceName, VK_VERSION_MAJOR(pp.driverVersion), VK_VERSION_MINOR(pp.driverVersion));
    float q = 1;
    VkDeviceQueueCreateInfo Q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &q};
    const char *ext[] = {"VK_ANDROID_external_memory_android_hardware_buffer", "VK_EXT_queue_family_foreign"};
    VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &Q, .enabledExtensionCount = 2, .ppEnabledExtensionNames = ext};
    VkDevice d; T(vkCreateDevice(pd, &dc, 0, &d));
    VkQueue qu; vkGetDeviceQueue(d, 0, 0, &qu);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID getp = (void *)vkGetDeviceProcAddr(d, "vkGetAndroidHardwareBufferPropertiesANDROID");
    AHardwareBuffer *ab[2]; VkImage im[2]; VkImageView iv[2];
    for (int i = 0; i < 2; i++) {
        ab[i] = alloc(w, h, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | (i ? 0 : AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY));
        VkAndroidHardwareBufferPropertiesANDROID bp = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
        T(getp(d, ab[i], &bp));
        VkExternalMemoryImageCreateInfo em = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &em, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {w, h, 1}, 1, 1, 1, 0,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
        T(vkCreateImage(d, &ci, 0, &im[i]));
        VkImportAndroidHardwareBufferInfoANDROID ih = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, 0, ab[i]};
        VkMemoryDedicatedAllocateInfo de = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &ih, im[i]};
        int k = 0; while (k < 31 && !(bp.memoryTypeBits >> k & 1)) k++;
        VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &de, bp.allocationSize, k};
        VkDeviceMemory m; T(vkAllocateMemory(d, &ma, 0, &m)); T(vkBindImageMemory(d, im[i], m, 0));
        VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, im[i], VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, {1, 0, 1, 0, 1}};
        T(vkCreateImageView(d, &vc, 0, &iv[i]));
    }
    VkBuffer bu; VkDeviceMemory bm; void *map;
    VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = w * h * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    T(vkCreateBuffer(d, &bc, 0, &bu));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(d, bu, &mr);
    unsigned k = 0; while (k < mp.memoryTypeCount && !((mr.memoryTypeBits >> k & 1) && (mp.memoryTypes[k].propertyFlags & 6) == 6)) k++;
    VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, k};
    T(vkAllocateMemory(d, &ma, 0, &bm)); T(vkBindBufferMemory(d, bu, bm, 0)); T(vkMapMemory(d, bm, 0, VK_WHOLE_SIZE, 0, &map));
    VkAttachmentDescription at = {0, VK_FORMAT_R8G8B8A8_UNORM, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 2, 1, 0, VK_IMAGE_LAYOUT_GENERAL};
    VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription su = {.colorAttachmentCount = 1, .pColorAttachments = &ar};
    VkSubpassDependency sd = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT};
    VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &at, 1, &su, 1, &sd};
    VkRenderPass rp; T(vkCreateRenderPass(d, &rc, 0, &rp));
    VkShaderModule sm[2];
    VkShaderModuleCreateInfo sc = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof VSP, VSP}; T(vkCreateShaderModule(d, &sc, 0, &sm[0]));
    sc.codeSize = sizeof FSP; sc.pCode = FSP; T(vkCreateShaderModule(d, &sc, 0, &sm[1]));
    VkDescriptorSetLayoutBinding lb = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0};
    VkDescriptorSetLayoutCreateInfo lc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &lb};
    VkDescriptorSetLayout sl; T(vkCreateDescriptorSetLayout(d, &lc, 0, &sl));
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &sl, 1, &pr};
    VkPipelineLayout pl; T(vkCreatePipelineLayout(d, &pc, 0, &pl));
    VkPipelineShaderStageCreateInfo ss[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, sm[0], "main", 0}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, sm[1], "main", 0}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0};
    VkViewport vp = {0, 0, w, h, 0, 1}; VkRect2D sr = {{0, 0}, {w, h}};
    VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sr};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineColorBlendAttachmentState ba = {1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, 0, 1, 0, 0, 15};
    VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkGraphicsPipelineCreateInfo gc = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = ss, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vs,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &bs, .layout = pl, .renderPass = rp};
    VkPipeline pi; double t = now(); T(vkCreateGraphicsPipelines(d, 0, 1, &gc, 0, &pi)); P("SO dung_shader_vk %.0f\n", now() - t);
    VkFramebuffer fb[2];
    for (int i = 0; i < 2; i++) { VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1, &iv[i], w, h, 1}; T(vkCreateFramebuffer(d, &fc, 0, &fb[i])); }
    VkSampler sa; VkSamplerCreateInfo sz = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = 1, .minFilter = 1}; T(vkCreateSampler(d, &sz, 0, &sa));
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 1, &ps}; VkDescriptorPool dq; T(vkCreateDescriptorPool(d, &dp, 0, &dq));
    VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dq, 1, &sl}; VkDescriptorSet ds; T(vkAllocateDescriptorSets(d, &da, &ds));
    VkDescriptorImageInfo di = {sa, iv[0], VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wd = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di, 0, 0}; vkUpdateDescriptorSets(d, 1, &wd, 0, 0);
    VkCommandPoolCreateInfo cc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; VkCommandPool cp; T(vkCreateCommandPool(d, &cc, 0, &cp));
    VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, cp, 0, 1}; VkCommandBuffer cb; T(vkAllocateCommandBuffers(d, &ca, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; T(vkBeginCommandBuffer(cb, &bi));
    // ảnh 0: tô một màu; ảnh 1: vẽ lớp kính lấy từ ảnh 0, rồi chép ra bộ nhớ thường
    VkClearValue cv = {{{.5f, .25f, .75f, 1}}}, black = {{{0, 0, 0, 1}}};
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb[0], {{0, 0}, {w, h}}, 1, &cv};
    vkCmdBeginRenderPass(cb, &rb, 0); vkCmdEndRenderPass(cb);
    rb.framebuffer = fb[1]; rb.pClearValues = &black;
    vkCmdBeginRenderPass(cb, &rb, 0);
    float push[4] = {0, 0, 9, 0};
    vkCmdPushConstants(cb, pl, pr.stageFlags, 0, 16, push); vkCmdBindDescriptorSets(cb, 0, pl, 0, 1, &ds, 0, 0); vkCmdBindPipeline(cb, 0, pi); vkCmdDraw(cb, 4, 1, 0, 0);
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy bic = {.imageSubresource = {1, 0, 0, 1}, .imageExtent = {w, h, 1}};
    vkCmdCopyImageToBuffer(cb, im[1], VK_IMAGE_LAYOUT_GENERAL, bu, 1, &bic);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, 0, 0, 0);
    T(vkEndCommandBuffer(cb));
    VkSubmitInfo sb = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    T(vkQueueSubmit(qu, 1, &sb, 0)); T(vkQueueWaitIdle(qu));
    // giữa khung: màu nền tăng bão hoà 1.6 lần; góc: ngoài khung bo nên đen
    const uint8_t *px = map, *m = px + (h / 2 * w + w / 2) * 4;
    float c[3] = {.5f, .25f, .75f}, y = .2126f * c[0] + .7152f * c[1] + .0722f * c[2];
    int bad = px[0] + px[1] + px[2] > 6;
    for (int i = 0; i < 3; i++) bad |= fabsf(m[i] - 255 * fminf(1, fmaxf(0, y + (c[i] - y) * 1.6f))) > 4;
    sprintf(why, "màu sai: giữa %d %d %d góc %d %d %d", m[0], m[1], m[2], px[0], px[1], px[2]);
    kq("vulkan", !bad, why);
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "rieng")) {   // chạy lệnh trong vùng gắn ổ riêng, hệ thống không thấy gì
        if (unshare(CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) { perror("tách vùng gắn ổ"); return 9; }
        execvp(argv[2], argv + 2);
        perror(argv[2]);
        return 9;
    }
    alarm(75);   // GPU treo thì thôi, không chờ mãi
    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint a, b, n = 0;
    if (!eglInitialize(dpy, &a, &b)) { kq("egl", 0, "không khởi động được EGL"); return 1; }
    EGLint at[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE}, ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLConfig cf;
    eglChooseConfig(dpy, at, &cf, 1, &n);
    EGLContext x = n ? eglCreateContext(dpy, cf, 0, ca) : 0;
    EGLSurface s = n ? eglCreatePbufferSurface(dpy, cf, pb) : 0;
    if (!x || !eglMakeCurrent(dpy, s, s, x)) { kq("egl", 0, "không tạo được ngữ cảnh vẽ"); return 1; }
    P("GL %s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    kq("egl", 1, "");
    clientBuffer = (void *)eglGetProcAddress("eglGetNativeClientBufferANDROID");
    imageTexture = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    fill = prog(VS, FILL);
    copy2d = prog(VS, "#version 300 es\nprecision highp float;in vec2 u;out vec4 o;uniform sampler2D t;void main(){o=texture(t,u);}");
    copyOes = prog(VS, "#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\nprecision highp float;in vec2 u;out vec4 o;uniform samplerExternalOES t;void main(){o=texture(t,u);}");
    const uint64_t G = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT, O = AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    testRgb("gl_rgba", 384, 384, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, G, 1);
    testRgb("gl_man_hinh", 1080, 2340, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, G | O, 1);
    testRgb("gl_rgbx", 1080, 2340, AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM, G | O, 1);
    testRgb("gl_565", 512, 256, AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM, G, 9);
    testRgb("gl_10bit", 1080, 2340, AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM, G | O, 1);
    testRgb("gl_fp16", 1080, 2340, AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT, G | O, 1);
    testRgb("gl_cpu", 333, 77, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, G | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, 1);
    testYuv();
    heavy();
    perf();
    vulkan();
    P("XONG\n");
    _exit(0);
}

// The mod's own drawing in the headset's images (the belt's balls: throw.c vr_belt_balls), after the game's image is
// copied in (vrmod.c copy_eye): each ball a square in the image whose fragments ray-trace the sphere (shaders/ball.*,
// no meshes). Drawn over the game's image - no depth from the game (the balls are close, at your waist and in your
// hands). Eye space from the frame's own eye pose and the image's tangents (VrShot), so they stay put on your body.
//
// A party ball shows its Pokemon's icon on top: the game's own small icon (romfs bin/appli/res_pokemon/icon_pokemon_s,
// BC7 in Tegra block-linear layout: unswizzled here, uploaded as BC7 sRGB), read from <game>/extracted/romfs once.
//
// LEGENDSVR_SC_SHOT=<present>: that present's eye 0 as the headset gets it (with the balls) to <game>/legendsvr_eye.ppm
// (a test: the desktop window and the recomp's shots show the game's image only).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "ball_spv.h"
#include "vrmod.h"

static VkDevice g_dev;
static VkPhysicalDevice g_pd;
static VkQueue g_queue;
static VkFormat g_fmt;
static VkRenderPass g_rp;
static VkPipelineLayout g_layout;
static VkPipeline g_pipe;
static bool g_failed;
static struct { VkImage img; uint32_t w, h; VkFormat fmt; VkImageView view; VkFramebuffer fb; } g_fbs[32];
static VkDescriptorSetLayout g_dsl;
static VkDescriptorPool g_dpool;
static VkSampler g_samp;
typedef struct {
    int sp, form;
    bool shiny, ready, failed;
    VkImage img;
    VkDeviceMemory mem, smem;
    VkBuffer stage;
    VkImageView view;
    VkDescriptorSet set;
    uint32_t w, h;
} Icon;
static Icon g_icons[24];  // (slot 0: the blank one - no icon)

typedef struct { float c_r[4], up[4], face[4], tn[4], top[4]; } Push;

void vr_draw_init(VkDevice dev, VkPhysicalDevice pd, VkQueue queue) { g_dev = dev, g_pd = pd, g_queue = queue; }

static VkShaderModule module(const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, bytes, code};
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(g_dev, &ci, NULL, &m);
    return m;
}

static bool pipeline(VkFormat fmt) {
    if (g_pipe && fmt == g_fmt) return true;
    if (g_failed || !g_dev) return false;
    if (g_pipe) vkDestroyPipeline(g_dev, g_pipe, NULL), g_pipe = VK_NULL_HANDLE;  // (a new format: rare - a new swapchain)
    if (g_rp) vkDestroyRenderPass(g_dev, g_rp, NULL), g_rp = VK_NULL_HANDLE;
    VkAttachmentDescription at = {0, fmt, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
                                  VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
    VkRenderPassCreateInfo rpi = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &at, 1, &sp};
    if (vkCreateRenderPass(g_dev, &rpi, NULL, &g_rp) != VK_SUCCESS) { g_failed = true; return false; }
    if (!g_layout) {
        VkDescriptorSetLayoutBinding bd = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo dli = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &bd};
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 24};
        VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 24, 1, &ps};
        VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR, si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, si.maxLod = 0;
        if (vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &g_dsl) != VK_SUCCESS || vkCreateDescriptorPool(g_dev, &dpi, NULL, &g_dpool) != VK_SUCCESS ||
            vkCreateSampler(g_dev, &si, NULL, &g_samp) != VK_SUCCESS) { g_failed = true; return false; }
        VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &g_dsl, 1, &pr};
        if (vkCreatePipelineLayout(g_dev, &li, NULL, &g_layout) != VK_SUCCESS) { g_failed = true; return false; }
    }
    VkShaderModule vs = module(k_ball_vert, sizeof k_ball_vert), fs = module(k_ball_frag, sizeof k_ball_frag);
    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
                                                 VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = {VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
                                              VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1, cb.pAttachments = &ba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2, pi.pStages = st, pi.pVertexInputState = &vi, pi.pInputAssemblyState = &ia, pi.pViewportState = &vp;
    pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cb, pi.pDynamicState = &ds;
    pi.layout = g_layout, pi.renderPass = g_rp;
    VkResult r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_pipe) : VK_ERROR_INITIALIZATION_FAILED;
    if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
    if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    if (r != VK_SUCCESS) { VLOG("draw: no pipeline (%d)\n", (int)r); g_failed = true; return false; }
    g_fmt = fmt;
    VLOG("draw: the belt's balls drawn in the headset's images (format %d)\n", (int)fmt);
    return true;
}

static VkFramebuffer framebuffer(VkImage img, VkFormat fmt, uint32_t w, uint32_t h) {
    int freei = -1;
    for (int i = 0; i < 32; i++) {
        if (g_fbs[i].img == img && g_fbs[i].w == w && g_fbs[i].h == h && g_fbs[i].fmt == fmt) return g_fbs[i].fb;
        if (freei < 0 && !g_fbs[i].img) freei = i;
    }
    if (freei < 0) return VK_NULL_HANDLE;  // (more images than ever expected: an old swapchain's are kept, never reused)
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D, fmt, {0},
                                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    if (vkCreateImageView(g_dev, &vi, NULL, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, g_rp, 1, &view, w, h, 1};
    VkFramebuffer fb;
    if (vkCreateFramebuffer(g_dev, &fi, NULL, &fb) != VK_SUCCESS) { vkDestroyImageView(g_dev, view, NULL); return VK_NULL_HANDLE; }
    g_fbs[freei].img = img, g_fbs[freei].w = w, g_fbs[freei].h = h, g_fbs[freei].fmt = fmt, g_fbs[freei].view = view, g_fbs[freei].fb = fb;
    return fb;
}

// q's conjugate applied to v (local space -> the eye's)
static void inv_rot(const float q[4], const float v[3], float out[3]) {
    float x = -q[0], y = -q[1], z = -q[2], w = q[3];
    float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    out[0] = v[0] + w * tx + (y * tz - z * ty), out[1] = v[1] + w * ty + (z * tx - x * tz), out[2] = v[2] + w * tz + (x * ty - y * tx);
}


static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
        if ((bits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want) return t;
    return UINT32_MAX;
}
static uint64_t rd64(const uint8_t *b, size_t at) { uint64_t v; memcpy(&v, b + at, 8); return v; }
static uint32_t rd32(const uint8_t *b, size_t at) { uint32_t v; memcpy(&v, b + at, 4); return v; }

// The icon's BC7 blocks, in rows (Tegra block linear undone: 64-byte x 8-row GOBs, block_height GOBs high) - NULL: not one
static uint8_t *icon_blocks(const char *path, uint32_t *w, uint32_t *h) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static uint8_t file[1 << 20];
    size_t n = fread(file, 1, sizeof file, f);
    fclose(f);
    if (n < 0x40 || memcmp(file, "BNTX", 4) || rd32(file, 0x24) < 1) return NULL;
    uint64_t arr = rd64(file, 0x28);
    if (arr + 8 > n) return NULL;
    uint64_t t = rd64(file, arr);
    if (t + 0x78 > n || memcmp(file + t, "BRTI", 4)) return NULL;
    uint32_t fmt = rd32(file, t + 0x1c), tile = file[t + 0x12] | file[t + 0x13] << 8;
    *w = rd32(file, t + 0x24), *h = rd32(file, t + 0x28);
    if ((fmt >> 8) != 0x20 || tile == 1 || *w > 1024 || *h > 1024 || (*w & 3) || (*h & 3)) return NULL;  // (BC7, block linear)
    uint64_t mp = rd64(file, t + 0x70);
    if (mp + 8 > n) return NULL;
    uint64_t base = rd64(file, mp);
    size_t wb = *w / 4, hb = *h / 4, row = wb * 16, bh = (size_t)1 << rd32(file, t + 0x34);
    while (bh > 1 && hb <= (bh / 2) * 8) bh /= 2;
    size_t wg = (row + 63) / 64, size = wg * 512 * bh * ((hb + 8 * bh - 1) / (8 * bh));
    if (base + size > n) return NULL;
    uint8_t *out = malloc(row * hb);
    for (size_t y = 0; y < hb; y++)
        for (size_t x = 0; x < row; x += 16) {
            size_t g = (y / (8 * bh)) * 512 * bh * wg + (x / 64) * 512 * bh + ((y % (8 * bh)) / 8) * 512, xx = x % 64, yy = y % 8;
            memcpy(out + y * row + x, file + base + g + (xx / 32) * 256 + (yy / 2) * 64 + ((xx % 32) / 16) * 32 + (yy % 2) * 16, 16);
        }
    return out;
}

// The icon of (species, form, shiny), uploaded on cb the first time (slot 0: blank)
static Icon *icon(VkCommandBuffer cb, int sp, int form, bool shiny) {
    int fr = -1;
    for (int i = 0; i < 24; i++) {
        Icon *c = &g_icons[i];
        if ((c->ready || c->failed) && c->sp == sp && c->form == form && c->shiny == shiny) return c->ready ? c : &g_icons[0];
        if (fr < 0 && i > 0 && !c->ready && !c->failed) fr = i;
    }
    if (sp && fr < 0) return &g_icons[0];
    Icon *c = sp ? &g_icons[fr] : &g_icons[0];
    c->sp = sp, c->form = form, c->shiny = shiny, c->failed = true;
    uint8_t *blocks = NULL;
    uint32_t w = 4, h = 4;
    if (sp) {
        const char *root = vr_api->abi >= 4 && vr_api->data_root ? vr_api->data_root() : ".";
        char path[1200];
        for (int tryi = 0; tryi < 4 && !blocks; tryi++) {  // (its form, its shininess; then plainer)
            int fm = tryi & 1 ? 0 : form;
            char rare = tryi < 2 && shiny ? 'r' : 'n';
            snprintf(path, sizeof path, "%s/extracted/romfs/bin/appli/res_pokemon/icon_pokemon_s/pokeicon_s_%04d_%03d_000_n_00000000_fn_%c.bntx",
                     root && *root ? root : ".", sp, fm, rare);
            blocks = icon_blocks(path, &w, &h);
        }
        if (!blocks) { VLOG("draw: no icon for species %d form %d\n", sp, form); return &g_icons[0]; }
    } else blocks = calloc(1, 16);  // (a blank: one BC7 block of zeros - transparent)
    size_t bytes = (size_t)(w / 4) * (h / 4) * 16;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_BC7_SRGB_BLOCK, {w, h, 1}, 1, 1,
                            VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkMemoryRequirements mr;
    void *m = NULL;
    bool ok = vkCreateBuffer(g_dev, &bi, NULL, &c->stage) == VK_SUCCESS;
    if (ok) {
        vkGetBufferMemoryRequirements(g_dev, c->stage, &mr);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
                                   mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        ok = ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(g_dev, &ai, NULL, &c->smem) == VK_SUCCESS &&
             vkBindBufferMemory(g_dev, c->stage, c->smem, 0) == VK_SUCCESS && vkMapMemory(g_dev, c->smem, 0, VK_WHOLE_SIZE, 0, &m) == VK_SUCCESS;
        if (ok) memcpy(m, blocks, bytes), vkUnmapMemory(g_dev, c->smem);
    }
    free(blocks);
    if (ok) ok = vkCreateImage(g_dev, &ii, NULL, &c->img) == VK_SUCCESS;
    if (ok) {
        vkGetImageMemoryRequirements(g_dev, c->img, &mr);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        ok = ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(g_dev, &ai, NULL, &c->mem) == VK_SUCCESS &&
             vkBindImageMemory(g_dev, c->img, c->mem, 0) == VK_SUCCESS;
    }
    if (ok) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, c->img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_BC7_SRGB_BLOCK, {0},
                                    {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_dpool, 1, &g_dsl};
        ok = vkCreateImageView(g_dev, &vi, NULL, &c->view) == VK_SUCCESS && vkAllocateDescriptorSets(g_dev, &da, &c->set) == VK_SUCCESS;
    }
    if (!ok) { VLOG("draw: an icon couldn't be made\n"); return &g_icons[0]; }
    VkDescriptorImageInfo di = {g_samp, c->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wd = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, c->set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di};
    vkUpdateDescriptorSets(g_dev, 1, &wd, 0, NULL);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, c->img,
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyBufferToImage(cb, c->stage, c->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    c->w = w, c->h = h, c->ready = true, c->failed = false;
    if (sp) VLOG("draw: icon of species %d%s (%ux%u)\n", sp, shiny ? " (shiny)" : "", w, h);
    return c;
}

// The balls into dst (in COLOR_ATTACHMENT_OPTIMAL, as copy_eye leaves it)
void vr_draw_balls(VkCommandBuffer cb, VkImage dst, VkFormat fmt, uint32_t w, uint32_t h, const VrShot *s) {
    if (!s->valid || s->rx <= 0 || s->ry <= 0) return;
    VrBall balls[12];
    int n = vr_belt_balls(s, balls, 12);
    if (n <= 0 || !pipeline(fmt)) return;
    VkFramebuffer fb = framebuffer(dst, fmt, w, h);
    if (!fb) return;
    Icon *ic[12];  // (outside the render pass: a new icon's upload)
    Icon *blank = icon(cb, 0, 0, false);
    if (!blank->ready) return;
    for (int i = 0; i < n; i++) ic[i] = balls[i].species ? icon(cb, balls[i].species, balls[i].form, balls[i].shiny) : blank;
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, g_rp, fb, {{0, 0}, {w, h}}, 0, NULL};
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipe);
    VkViewport v = {0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc = {{0, 0}, {w, h}};
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &sc);
    static const float up[3] = {0, 1, 0};
    for (int i = 0; i < n; i++) {
        const VrBall *b = &balls[i];
        float rel[3] = {b->p[0] - s->pose.p[0], b->p[1] - s->pose.p[1], b->p[2] - s->pose.p[2]}, c[3], u[3], f[3];
        inv_rot(s->pose.q, rel, c);
        if (-c[2] < b->r * 1.5f) continue;  // (behind the eye, or too close to draw)
        inv_rot(s->pose.q, up, u);
        inv_rot(s->pose.q, b->face, f);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_layout, 0, 1, &ic[i]->set, 0, NULL);
        Push p = {{c[0], c[1], c[2], b->r}, {u[0], u[1], u[2], ic[i] != blank ? 1.0f : 0.0f}, {f[0], f[1], f[2], b->highlight}, {s->rx, s->ry, 0, 0},
                  {b->top[0], b->top[1], b->top[2], 1}};
        vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdDraw(cb, 4, 1, 0, 0);
    }
    vkCmdEndRenderPass(cb);
}

// ---- the test shot (LEGENDSVR_SC_SHOT): dst copied to a host buffer on this frame's commands, written once submitted
static VkBuffer g_rb;
static VkDeviceMemory g_rbm;
static uint32_t g_rbw, g_rbh;
static bool g_rb_pending;
void vr_draw_shot(VkCommandBuffer cb, VkImage dst, uint32_t w, uint32_t h, uint64_t present) {
    static long want = -1;
    if (want < 0) want = getenv("LEGENDSVR_SC_SHOT") ? atol(getenv("LEGENDSVR_SC_SHOT")) : 0;
    if (!want || (long)present != want || g_rb || !g_dev) return;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    if (vkCreateBuffer(g_dev, &bi, NULL, &g_rb) != VK_SUCCESS) return;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_dev, g_rb, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    uint32_t t = 0;
    for (; t < mp.memoryTypeCount; t++)
        if ((mr.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                                                (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, t};
    if (t == mp.memoryTypeCount || vkAllocateMemory(g_dev, &ai, NULL, &g_rbm) != VK_SUCCESS) return;
    vkBindBufferMemory(g_dev, g_rb, g_rbm, 0);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED, dst, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rb, 1, &r);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT, b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    g_rbw = w, g_rbh = h, g_rb_pending = true;
}
void vr_draw_shot_submitted(void) {  // (the frame's commands submitted: wait for them, write the picture)
    if (!g_rb_pending) return;
    g_rb_pending = false;
    vr_api->queue_lock();
    vkQueueWaitIdle(g_queue);
    vr_api->queue_unlock();
    void *m = NULL;
    if (vkMapMemory(g_dev, g_rbm, 0, VK_WHOLE_SIZE, 0, &m) != VK_SUCCESS) return;
    char path[1100];
    const char *root = vr_api->abi >= 4 && vr_api->data_root ? vr_api->data_root() : NULL;
    snprintf(path, sizeof path, "%s/legendsvr_eye.ppm", root && *root ? root : ".");
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%u %u\n255\n", g_rbw, g_rbh);
        const uint8_t *px = m;
        for (size_t i = 0; i < (size_t)g_rbw * g_rbh; i++) fwrite(px + i * 4, 1, 3, f);  // (RGBA; a BGRA image's red and blue swap)
        fclose(f);
        VLOG("draw: the headset's eye 0 written to %s\n", path);
    }
    vkUnmapMemory(g_dev, g_rbm);
}

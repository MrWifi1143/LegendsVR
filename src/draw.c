// The mod's own drawing in the headset's images (the belt's balls: throw.c vr_belt_balls), after the game's image is
// copied in (vrmod.c copy_eye): each ball a square in the image whose fragments ray-trace the sphere (shaders/ball.*,
// no meshes). Drawn over the game's image - no depth from the game (the balls are close, at your waist and in your
// hands). Eye space from the frame's own eye pose and the image's tangents (VrShot), so they stay put on your body.
//
// A party ball shows its Pokemon's icon on top: the game's own small icon (romfs bin/appli/res_pokemon/icon_pokemon_s,
// BC7 in Tegra block-linear layout: unswizzled here, uploaded as BC7 sRGB), read from the game's RomFS once (romfs.c vr_game_file).
//
// LEGENDSVR_SC_SHOT=<present>: that present's eye 0 as the headset gets it (with the balls) to <game>/legendsvr_eye.ppm
// (several, <a>,<b>,...: each to legendsvr_eye_<a>.ppm ...; each the first present at or after it)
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
static VkPipeline g_pipe, g_mpipe, g_fpipe;  // (the ray-traced sphere - a fallback; the game's ball models; the height menu)
static bool g_failed;
static struct { VkImage img; uint32_t w, h; VkFormat fmt; VkImageView view; VkFramebuffer fb; VkImage depth; VkDeviceMemory dmem; VkImageView dview; } g_fbs[32];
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
    bool has_paint;
    float paint[3];  // (the color it shows most - the belt's paint streak)
} Icon;
static Icon g_icons[24];  // (slot 0: the blank one - no icon)

typedef struct { float c_r[4], up[4], face[4], tn[4], top[4]; } Push;
typedef struct { float r0[4], r1[4], r2[4], tn[4], up[4], misc[4], paint[4]; } MeshPush;
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want);

// LEGENDSVR_BELT_MARKS (belt_marks): a party ball's mark - "paint" (the default: a streak of the color its Pokemon's
// icon shows most), "icon" (the icon on top), "both", "none"
static int g_marks = 2;  // (1 the icon, 2 the paint)
void vr_draw_init(VkDevice dev, VkPhysicalDevice pd, VkQueue queue) {
    g_dev = dev, g_pd = pd, g_queue = queue;
    const char *e = getenv("LEGENDSVR_BELT_MARKS");
    if (e) g_marks = !strcmp(e, "icon") ? 1 : !strcmp(e, "both") ? 3 : !strcmp(e, "none") ? 0 : 2;
}

static VkShaderModule module(const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, bytes, code};
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(g_dev, &ci, NULL, &m);
    return m;
}

// (the descriptor set layout, pool, sampler and pipeline layout the balls' drawing shares - over the picture and in it)
static bool common_objects(void) {
    if (!g_layout) {
        VkDescriptorSetLayoutBinding bd = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo dli = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &bd};
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 40};
        VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 40, 1, &ps};
        VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR, si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;  // (one mip each)
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, si.maxLod = 0;
        if (vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &g_dsl) != VK_SUCCESS || vkCreateDescriptorPool(g_dev, &dpi, NULL, &g_dpool) != VK_SUCCESS ||
            vkCreateSampler(g_dev, &si, NULL, &g_samp) != VK_SUCCESS) return false;
        VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(MeshPush)};
        VkDescriptorSetLayout sets[2] = {g_dsl, g_dsl};  // (0: the icon, 1: a model's color texture)
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 2, sets, 1, &pr};
        if (vkCreatePipelineLayout(g_dev, &li, NULL, &g_layout) != VK_SUCCESS) return false;
    }
    return true;
}

static bool pipeline(VkFormat fmt) {
    if (g_pipe && fmt == g_fmt) return true;
    if (g_failed || !g_dev) return false;
    if (g_pipe) vkDestroyPipeline(g_dev, g_pipe, NULL), g_pipe = VK_NULL_HANDLE;  // (a new format: rare - a new swapchain)
    if (g_rp) vkDestroyRenderPass(g_dev, g_rp, NULL), g_rp = VK_NULL_HANDLE;
    VkAttachmentDescription at = {0, fmt, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
                                  VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentDescription ats[2] = {at, {0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                           VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref, NULL, &dref};
    VkRenderPassCreateInfo rpi = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 2, ats, 1, &sp};
    if (vkCreateRenderPass(g_dev, &rpi, NULL, &g_rp) != VK_SUCCESS) { g_failed = true; return false; }
    if (!common_objects()) { g_failed = true; return false; }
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
    VkPipelineDepthStencilStateCreateInfo dss = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};  // (the sphere: none)
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2, pi.pStages = st, pi.pVertexInputState = &vi, pi.pInputAssemblyState = &ia, pi.pViewportState = &vp;
    pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cb, pi.pDynamicState = &ds;
    pi.pDepthStencilState = &dss, pi.layout = g_layout, pi.renderPass = g_rp;
    VkResult r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_pipe) : VK_ERROR_INITIALIZATION_FAILED;
    if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
    if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    if (r == VK_SUCCESS) {  // (the models: their vertices, depth tested, opaque)
        if (g_mpipe) vkDestroyPipeline(g_dev, g_mpipe, NULL), g_mpipe = VK_NULL_HANDLE;
        vs = module(k_mesh_vert, sizeof k_mesh_vert), fs = module(k_mesh_frag, sizeof k_mesh_frag);
        st[0].module = vs, st[1].module = fs;
        VkVertexInputBindingDescription vb = {0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
                                                   {2, 0, VK_FORMAT_R32G32_SFLOAT, 24}};
        VkPipelineVertexInputStateCreateInfo mvi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vb, 3, va};
        VkPipelineInputAssemblyStateCreateInfo mia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
                                                      VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineDepthStencilStateCreateInfo mds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        mds.depthTestEnable = mds.depthWriteEnable = VK_TRUE, mds.depthCompareOp = VK_COMPARE_OP_GREATER;
        VkPipelineColorBlendAttachmentState mba = {VK_FALSE, 0, 0, 0, 0, 0, 0, 0xf};
        VkPipelineColorBlendStateCreateInfo mcb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        mcb.attachmentCount = 1, mcb.pAttachments = &mba;
        pi.pVertexInputState = &mvi, pi.pInputAssemblyState = &mia, pi.pDepthStencilState = &mds, pi.pColorBlendState = &mcb;
        r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_mpipe) : VK_ERROR_INITIALIZATION_FAILED;
        if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
        if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    }
    if (r == VK_SUCCESS) {  // (the height menu: quads from their corners, blended, on top - no depth)
        if (g_fpipe) vkDestroyPipeline(g_dev, g_fpipe, NULL), g_fpipe = VK_NULL_HANDLE;
        vs = module(k_flat_vert, sizeof k_flat_vert), fs = module(k_flat_frag, sizeof k_flat_frag);
        st[0].module = vs, st[1].module = fs;
        pi.pVertexInputState = &vi, pi.pInputAssemblyState = &ia, pi.pDepthStencilState = &dss, pi.pColorBlendState = &cb;
        r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_fpipe) : VK_ERROR_INITIALIZATION_FAILED;
        if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
        if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    }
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
    // (its depth: the balls' own, cleared each draw - not the game's)
    VkImageCreateInfo di = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_D32_SFLOAT, {w, h, 1}, 1, 1,
                            VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
    VkImage depth;
    VkDeviceMemory dmem;
    VkImageView dview;
    VkMemoryRequirements mr;
    if (vkCreateImage(g_dev, &di, NULL, &depth) != VK_SUCCESS) return VK_NULL_HANDLE;
    vkGetImageMemoryRequirements(g_dev, depth, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, &dmem) != VK_SUCCESS) return VK_NULL_HANDLE;
    vkBindImageMemory(g_dev, depth, dmem, 0);
    VkImageViewCreateInfo dvi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, depth, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D32_SFLOAT, {0},
                                 {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &dvi, NULL, &dview) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkImageView views[2] = {view, dview};
    VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, g_rp, 2, views, w, h, 1};
    VkFramebuffer fb;
    if (vkCreateFramebuffer(g_dev, &fi, NULL, &fb) != VK_SUCCESS) { vkDestroyImageView(g_dev, view, NULL); return VK_NULL_HANDLE; }
    g_fbs[freei].img = img, g_fbs[freei].w = w, g_fbs[freei].h = h, g_fbs[freei].fmt = fmt, g_fbs[freei].view = view, g_fbs[freei].fb = fb;
    g_fbs[freei].depth = depth, g_fbs[freei].dmem = dmem, g_fbs[freei].dview = dview;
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
static uint8_t *blocks_mem(const uint8_t *file, size_t n, uint32_t *w, uint32_t *h);
static int g_blk_bpb = 16;                              // (the last blocks_mem's: bytes a block, its Vulkan format)
static VkFormat g_blk_fmt = VK_FORMAT_BC7_SRGB_BLOCK;
static uint8_t *icon_blocks(const char *path, uint32_t *w, uint32_t *h) {  // (path: in the game's RomFS)
    size_t n = 0;
    uint8_t *file = vr_game_file(path, &n), *b = file ? blocks_mem(file, n, w, h) : NULL;
    free(file);
    return b;
}
static uint8_t *blocks_mem(const uint8_t *file, size_t n, uint32_t *w, uint32_t *h) {
    if (n < 0x40 || memcmp(file, "BNTX", 4) || rd32(file, 0x24) < 1) return NULL;
    uint64_t arr = rd64(file, 0x28);
    if (arr + 8 > n) return NULL;
    uint64_t t = rd64(file, arr);
    if (t + 0x78 > n || memcmp(file + t, "BRTI", 4)) return NULL;
    uint32_t fmt = rd32(file, t + 0x1c), tile = file[t + 0x12] | file[t + 0x13] << 8;
    *w = rd32(file, t + 0x24), *h = rd32(file, t + 0x28);
    // (BC1 / BC2 / BC3 / BC7 - as sRGB: colors), block linear
    int bpb = (fmt >> 8) == 0x1a ? 8 : (fmt >> 8) == 0x1b || (fmt >> 8) == 0x1c || (fmt >> 8) == 0x20 ? 16 : 0;
    if (!bpb || tile == 1 || *w > 2048 || *h > 2048 || (*w & 3) || (*h & 3)) {
        VLOG("draw: a texture of format %x (%ux%u, tiling %u) not taken\n", fmt, *w, *h, tile);
        return NULL;
    }
    g_blk_bpb = bpb;
    g_blk_fmt = (fmt >> 8) == 0x1a ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : (fmt >> 8) == 0x1b ? VK_FORMAT_BC2_SRGB_BLOCK
              : (fmt >> 8) == 0x1c ? VK_FORMAT_BC3_SRGB_BLOCK : VK_FORMAT_BC7_SRGB_BLOCK;
    uint64_t mp = rd64(file, t + 0x70);
    if (mp + 8 > n) return NULL;
    uint64_t base = rd64(file, mp);
    size_t wb = *w / 4, hb = *h / 4, row = wb * (size_t)bpb, bh = (size_t)1 << rd32(file, t + 0x34);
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

// Blocks (rows; the last blocks_mem's format) into c's new image, uploaded on cb; its descriptor set made (blocks freed)
static bool upload(VkCommandBuffer cb, Icon *c, uint8_t *blocks, uint32_t w, uint32_t h) {
    size_t bytes = (size_t)(w / 4) * (h / 4) * (size_t)g_blk_bpb;
    VkFormat vf = g_blk_fmt;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, vf, {w, h, 1}, 1, 1,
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
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, c->img, VK_IMAGE_VIEW_TYPE_2D, vf, {0},
                                    {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_dpool, 1, &g_dsl};
        ok = vkCreateImageView(g_dev, &vi, NULL, &c->view) == VK_SUCCESS && vkAllocateDescriptorSets(g_dev, &da, &c->set) == VK_SUCCESS;
    }
    if (!ok) { VLOG("draw: a texture couldn't be made\n"); return false; }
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
    return true;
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
    if (sp && vr_api->title_id() == 0x0100F43008C44000ull) {  // (Z-A: in its romfs, read on a game thread - later)
        char zp[260], stem[200];  // (its folder: the catalog's - pm0753/pm0753_00_00/ for Fletchling; its icon/<stem>_00_<shiny>)
        int st = vr_model_stem(sp, form, stem, sizeof stem);
        if (st == 0) { c->failed = false; return &g_icons[0]; }  // (the catalog not read yet)
        if (st < 0) snprintf(stem, sizeof stem, "ik_pokemon/data/pm%04d/pm%04d_%02d_00/pm%04d_%02d_00", sp, sp, form, sp, form);
        const char *base = strrchr(stem, '/');
        snprintf(zp, sizeof zp, "%.*s/icon%s_00_%d.bntx", (int)(base - stem), stem, base, shiny ? 1 : 0);
        size_t zn = 0;
        const uint8_t *zd = vr_romfs_get(zp, &zn);
        if (!zd) {
            if (!vr_romfs_failed(zp)) { c->failed = false; return &g_icons[0]; }  // (not read yet: asked again next frame)
            VLOG("draw: no icon for species %d form %d\n", sp, form);
            return &g_icons[0];
        }
        blocks = blocks_mem(zd, zn, &w, &h);
        if (!blocks) { VLOG("draw: species %d's icon isn't BC7\n", sp); return &g_icons[0]; }
        c->has_paint = g_blk_fmt == VK_FORMAT_BC7_SRGB_BLOCK && vr_icon_color(blocks, w, h, c->paint);
    } else if (sp) {
        char path[200];
        for (int tryi = 0; tryi < 4 && !blocks; tryi++) {  // (its form, its shininess; then plainer)
            int fm = tryi & 1 ? 0 : form;
            char rare = tryi < 2 && shiny ? 'r' : 'n';
            snprintf(path, sizeof path, "bin/appli/res_pokemon/icon_pokemon_s/pokeicon_s_%04d_%03d_000_n_00000000_fn_%c.bntx", sp, fm, rare);
            blocks = icon_blocks(path, &w, &h);
        }
        if (!blocks) { VLOG("draw: no icon for species %d form %d\n", sp, form); return &g_icons[0]; }
        c->has_paint = g_blk_fmt == VK_FORMAT_BC7_SRGB_BLOCK && vr_icon_color(blocks, w, h, c->paint);
    } else blocks = calloc(1, 16), g_blk_bpb = 16, g_blk_fmt = VK_FORMAT_BC7_SRGB_BLOCK;  // (a blank: one BC7 block of zeros)
    if (!upload(cb, c, blocks, w, h)) return &g_icons[0];
    if (sp) VLOG("draw: icon of species %d%s (%ux%u)\n", sp, shiny ? " (shiny)" : "", w, h);
    return c;
}

// ---- the game's ball models (model.c reads them): Legends: Arceus' item_100 + k, k in the order of the ball item ids
typedef struct { bool tried, ok; VkBuffer vb, ib; VkDeviceMemory vm, im; uint32_t ni; float radius; Icon alb; } Model;
static Model g_models[10 + 28];  // (Arceus' item_100 + k: k; Z-A's ob02NN: 10 + NN)
static const char *const k_za_balls[28] = {NULL, "masterball", "ultraball", "greatball", "monsterball", "safariball", "netball",
    "diveball", "nestball", "repeatball", "timerball", "luxuryball", "premierball", "duskball", "healball", "quickball", "cherishball",
    "fastball", "levelball", "lureball", "heavyball", "loveball", "friendball", "moonball", "sportball", "dreamball", "parallelball",
    "homeball"};
// Z-A's ball NN (its romfs ik_chara/model_ob/ob02NN_00_<name>): its files - false until they're all read (asked again)
static bool za_model_files(int nn, const uint8_t **msh, size_t *mn, const uint8_t **mbf, size_t *bn, const uint8_t **alb, size_t *an, bool *failed) {
    char dir[96], p[224], tex[96];
    snprintf(dir, sizeof dir, "ik_chara/model_ob/ob02%02d_00_%s", nn, k_za_balls[nn]);
    snprintf(p, sizeof p, "%s/ob02%02d_00.trmsh", dir, nn); *msh = vr_romfs_get(p, mn); *failed = vr_romfs_failed(p);
    snprintf(p, sizeof p, "%s/ob02%02d_00.trmbf", dir, nn); *mbf = vr_romfs_get(p, bn); *failed |= vr_romfs_failed(p);
    size_t tn = 0;
    snprintf(p, sizeof p, "%s/ob02%02d_00.trmtr", dir, nn);
    const uint8_t *mtr = vr_romfs_get(p, &tn);
    *failed |= vr_romfs_failed(p);
    *alb = NULL;
    if (mtr && vr_material_albedo(mtr, tn, tex, sizeof tex)) {
        snprintf(p, sizeof p, "%s/%s", dir, tex);
        *alb = vr_romfs_get(p, an), *failed |= vr_romfs_failed(p);
    } else if (mtr) *failed = true;
    return *msh && *mbf && *alb;
}
static bool host_buffer(VkBufferUsageFlags use, const void *data, size_t bytes, VkBuffer *b, VkDeviceMemory *m) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, bytes, use};
    if (vkCreateBuffer(g_dev, &bi, NULL, b) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_dev, *b, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
                               mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    void *p = NULL;
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, m) != VK_SUCCESS || vkBindBufferMemory(g_dev, *b, *m, 0) != VK_SUCCESS ||
        vkMapMemory(g_dev, *m, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) return false;
    memcpy(p, data, bytes);
    vkUnmapMemory(g_dev, *m);
    return true;
}
static Model *model(VkCommandBuffer cb, int k) {
    if (k < 0 || k >= 10 + 28 || (k >= 10 && (k == 10 || !k_za_balls[k - 10]))) return NULL;
    Model *m = &g_models[k];
    if (m->tried) return m->ok ? m : NULL;
    if (k >= 10) {  // (Z-A: from its romfs)
        const uint8_t *msh, *mbf, *alb;
        size_t mn, bn, an;
        bool failed;
        if (!za_model_files(k - 10, &msh, &mn, &mbf, &bn, &alb, &an, &failed)) {
            if (failed) m->tried = true, VLOG("draw: Z-A ball model ob02%02d not read (the plain ball drawn)\n", k - 10);
            return NULL;
        }
        m->tried = true;
        float *v;
        uint32_t *ix, nv, ni, w = 0, h = 0;
        if (!vr_ball_mesh_mem(msh, mn, mbf, bn, &v, &nv, &ix, &ni)) { VLOG("draw: Z-A ball model ob02%02d not usable\n", k - 10); return NULL; }
        for (uint32_t i = 0; i < nv; i++) {
            float r = sqrtf(v[i * 8] * v[i * 8] + v[i * 8 + 1] * v[i * 8 + 1] + v[i * 8 + 2] * v[i * 8 + 2]);
            if (r > m->radius) m->radius = r;
        }
        bool ok = m->radius > 0 && host_buffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, v, (size_t)nv * 8 * sizeof(float), &m->vb, &m->vm) &&
                  host_buffer(VK_BUFFER_USAGE_INDEX_BUFFER_BIT, ix, (size_t)ni * 4, &m->ib, &m->im);
        free(v), free(ix);
        uint8_t *blocks = ok ? blocks_mem(alb, an, &w, &h) : NULL;
        if (!blocks || !upload(cb, &m->alb, blocks, w, h)) { VLOG("draw: Z-A ball model ob02%02d's texture not usable\n", k - 10); return NULL; }
        m->ni = ni, m->ok = true;
        VLOG("draw: Z-A ball model ob02%02d_00 (%u vertices, %u triangles, radius %.3f m)\n", k - 10, nv, ni / 3, m->radius);
        return m;
    }
    m->tried = true;
    char dir[200], name[32], tex[300];
    snprintf(name, sizeof name, "item_%03d", 100 + k);
    snprintf(dir, sizeof dir, "bin/chara/data/item/%s", name);
    float *v;
    uint32_t *ix, nv, ni;
    if (!vr_ball_mesh(dir, name, &v, &nv, &ix, &ni)) { VLOG("draw: no ball model %s (the plain ball drawn)\n", name); return NULL; }
    for (uint32_t i = 0; i < nv; i++) {
        float r = sqrtf(v[i * 8] * v[i * 8] + v[i * 8 + 1] * v[i * 8 + 1] + v[i * 8 + 2] * v[i * 8 + 2]);
        if (r > m->radius) m->radius = r;
    }
    bool ok = m->radius > 0 && host_buffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, v, (size_t)nv * 8 * sizeof(float), &m->vb, &m->vm) &&
              host_buffer(VK_BUFFER_USAGE_INDEX_BUFFER_BIT, ix, (size_t)ni * 4, &m->ib, &m->im);
    free(v), free(ix);
    uint32_t w = 0, h = 0;
    snprintf(tex, sizeof tex, "%s/%s_obj_alb.bntx", dir, name);
    uint8_t *blocks = ok ? icon_blocks(tex, &w, &h) : NULL;
    if (!blocks || !upload(cb, &m->alb, blocks, w, h)) { VLOG("draw: ball model %s not usable\n", name); return NULL; }
    m->ni = ni, m->ok = true;
    VLOG("draw: ball model %s (%u vertices, %u triangles, radius %.3f m)\n", name, nv, ni / 3, m->radius);
    return m;
}

// The balls into dst (in COLOR_ATTACHMENT_OPTIMAL, as copy_eye leaves it)
void vr_draw_balls(VkCommandBuffer cb, VkImage dst, VkFormat fmt, uint32_t w, uint32_t h, const VrShot *s) {
    if (getenv("LEGENDSVR_BELT_DEBUG") && vr_present_count % 30 == 1)
        VLOG("belt draw0: present %llu valid %d rx %.2f ry %.2f\n", (unsigned long long)vr_present_count, s->valid, s->rx, s->ry);
    if (!s->valid || s->rx <= 0 || s->ry <= 0) return;
    VrBall balls[12];
    int n = vr_belt_balls(s, balls, 12);
    {   // (LEGENDSVR_BELT_DEBUG: what's drawn - how many, the first in the eye's space)
        static int dbg = -1;
        if (dbg < 0) dbg = getenv("LEGENDSVR_BELT_DEBUG") != NULL;
        static int calls;
        if (dbg && vr_present_count > 3050 && (++calls % 10) == 0 && calls < 400) {
            float c[3] = {0, 0, 0};
            if (n > 0) { float rel[3] = {balls[0].p[0] - s->pose.p[0], balls[0].p[1] - s->pose.p[1], balls[0].p[2] - s->pose.p[2]}; inv_rot(s->pose.q, rel, c); }
            VLOG("belt draw: present %llu %d balls, the first in the eye's space %.2f %.2f %.2f (head %.2f %.2f %.2f, eye %.2f %.2f %.2f q %.2f %.2f %.2f %.2f)\n",
                 (unsigned long long)vr_present_count, n, c[0], c[1], c[2], s->head.p[0], s->head.p[1], s->head.p[2], s->pose.p[0], s->pose.p[1], s->pose.p[2],
                 s->pose.q[0], s->pose.q[1], s->pose.q[2], s->pose.q[3]);
        }
    }
    if (n <= 0 || !pipeline(fmt)) return;
    VkFramebuffer fb = framebuffer(dst, fmt, w, h);
    if (!fb) return;
    Icon *ic[12];  // (outside the render pass: a new icon's upload)
    Icon *blank = icon(cb, 0, 0, false);
    if (!blank->ready) return;
    Model *md[12];
    for (int i = 0; i < n; i++) {
        ic[i] = balls[i].species ? icon(cb, balls[i].species, balls[i].form, balls[i].shiny) : blank;
        md[i] = g_mpipe ? model(cb, balls[i].model) : NULL;
    }
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkClearValue clear[2] = {{{{0, 0, 0, 0}}}, {.depthStencil = {0.0f, 0}}};  // (depth reversed: 0 far)
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, g_rp, fb, {{0, 0}, {w, h}}, 2, clear};
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipe);
    VkViewport v = {0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc = {{0, 0}, {w, h}};
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &sc);
    static const float up[3] = {0, 1, 0};
    float ue[3];
    inv_rot(s->pose.q, up, ue);
    bool mp = false;
    for (int i = 0; i < n; i++) {  // (the models first: their pipeline)
        const VrBall *b = &balls[i];
        if (!md[i]) continue;
        float rel[3] = {b->p[0] - s->pose.p[0], b->p[1] - s->pose.p[1], b->p[2] - s->pose.p[2]}, c[3];
        inv_rot(s->pose.q, rel, c);
        if (-c[2] < b->r * 1.5f) continue;
        // (its axes: +y its up, +z where the button faces, +x = y x z; to the eye, scaled to the ball's radius)
        float Y[3] = {b->up[0], b->up[1], b->up[2]}, Z[3] = {b->face[0], b->face[1], b->face[2]};
        float X[3] = {Y[1] * Z[2] - Y[2] * Z[1], Y[2] * Z[0] - Y[0] * Z[2], Y[0] * Z[1] - Y[1] * Z[0]}, xe[3], ye[3], ze[3];
        float k = b->r / md[i]->radius;
        inv_rot(s->pose.q, X, xe), inv_rot(s->pose.q, Y, ye), inv_rot(s->pose.q, Z, ze);
        MeshPush p = {{xe[0] * k, ye[0] * k, ze[0] * k, c[0]}, {xe[1] * k, ye[1] * k, ze[1] * k, c[1]}, {xe[2] * k, ye[2] * k, ze[2] * k, c[2]},
                      {s->rx, s->ry, 0.01f, 0}, {ue[0], ue[1], ue[2], 0},
                      {b->highlight, ic[i] != blank && (g_marks & 1) ? 1.0f : 0.0f, ic[i] != blank && ic[i]->has_paint && (g_marks & 2) ? 1.0f : 0.0f, 0},
                      {ic[i]->paint[0], ic[i]->paint[1], ic[i]->paint[2], 1}};
        if (!mp) mp = true, vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_mpipe);
        VkDescriptorSet sets[2] = {ic[i]->set, md[i]->alb.set};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_layout, 0, 2, sets, 0, NULL);
        vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cb, 0, 1, &md[i]->vb, &zero);
        vkCmdBindIndexBuffer(cb, md[i]->ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, md[i]->ni, 1, 0, 0, 0);
    }
    if (mp) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipe);
    for (int i = 0; i < n; i++) {  // (the plain balls: no model for them)
        const VrBall *b = &balls[i];
        if (md[i]) continue;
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

// ---- in the scene (vrmod.c larecomp_plugin_scene_draw - the recomp's call where the game's 3D scene is done and its
// interface not yet, plugin.h): the same balls drawn into the game's own picture, each fragment tested against the
// scene's depth (shaders/scene.glsl: the game's projection from its per-view constants) - a coat's edge, an arm or the
// fingers in front hide them; lit by the picture's own brightness around them (the picture shrunk to 64 x 64 and its
// mips, each frame). Our own depth (cleared) sorts the balls' faces among themselves.
#include "plugin.h"
typedef struct { float r0[4], r1[4], r2[4], tn[4], up[4], misc[4], paint[4], dz[4]; } SMeshPush;
typedef struct { float c_r[4], up[4], face[4], tn[4], top[4], dz[4], px[4]; } SBallPush;
static VkPipelineLayout g_slayout;
static VkPipeline g_sbpipe, g_smpipe;  // (the plain balls, the models: in the scene)
static VkFormat g_sfmt;
static bool g_sfailed;
static VkDescriptorPool g_sdpool;
static VkDescriptorSet g_sdset[16], g_savg_set;  // (the scene's depth: a set for each call, round; the shrunk picture)
static int g_sdnext;
static VkSampler g_snear, g_smip;
static struct { VkImage img; VkDeviceMemory mem; VkImageView view; bool laid; } g_avg;  // (64 x 64 RGBA8, 7 mips)
#define AVG_N 64
#define AVG_MIPS 7
static struct { VkImage img; VkDeviceMemory mem; VkImageView view; uint32_t w, h; bool laid; } g_sdep[8];  // (our own depth, by size)

static bool own_image(VkImageCreateInfo *ii, VkImageAspectFlags aspect, VkImage *img, VkDeviceMemory *mem, VkImageView *view) {
    VkMemoryRequirements mr;
    if (vkCreateImage(g_dev, ii, NULL, img) != VK_SUCCESS) return false;
    vkGetImageMemoryRequirements(g_dev, *img, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, mem) != VK_SUCCESS) return false;
    vkBindImageMemory(g_dev, *img, *mem, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, *img, VK_IMAGE_VIEW_TYPE_2D, ii->format, {0},
                                {aspect, 0, ii->mipLevels, 0, 1}};
    return vkCreateImageView(g_dev, &vi, NULL, view) == VK_SUCCESS;
}

static bool scene_objects(VkFormat fmt) {
    if (g_sfailed) return false;
    if (g_smpipe && fmt == g_sfmt) return true;
    if (!common_objects()) { g_sfailed = true; return false; }
    if (!g_slayout) {
        VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SMeshPush)};
        VkDescriptorSetLayout sets[4] = {g_dsl, g_dsl, g_dsl, g_dsl};  // (the icon, the model's texture, the scene's depth, the shrunk picture)
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 4, sets, 1, &pr};
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 17};
        VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 17, 1, &ps};
        VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST, si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, si.maxLod = 0;
        VkSamplerCreateInfo mi = si;
        mi.magFilter = mi.minFilter = VK_FILTER_LINEAR, mi.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR, mi.maxLod = AVG_MIPS;
        if (vkCreatePipelineLayout(g_dev, &li, NULL, &g_slayout) != VK_SUCCESS || vkCreateDescriptorPool(g_dev, &dpi, NULL, &g_sdpool) != VK_SUCCESS ||
            vkCreateSampler(g_dev, &si, NULL, &g_snear) != VK_SUCCESS || vkCreateSampler(g_dev, &mi, NULL, &g_smip) != VK_SUCCESS) {
            g_sfailed = true;
            return false;
        }
        VkDescriptorSetLayout l17[17];
        for (int i = 0; i < 17; i++) l17[i] = g_dsl;
        VkDescriptorSet sets17[17];
        VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_sdpool, 17, l17};
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {AVG_N, AVG_N, 1}, AVG_MIPS, 1,
                                VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        if (vkAllocateDescriptorSets(g_dev, &da, sets17) != VK_SUCCESS || !own_image(&ii, VK_IMAGE_ASPECT_COLOR_BIT, &g_avg.img, &g_avg.mem, &g_avg.view)) {
            g_sfailed = true;
            VLOG("draw: in the scene - no descriptor sets / picture image (over the picture instead)\n");
            return false;
        }
        memcpy(g_sdset, sets17, sizeof g_sdset), g_savg_set = sets17[16];
        VkDescriptorImageInfo di = {g_smip, g_avg.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wd = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_savg_set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di};
        vkUpdateDescriptorSets(g_dev, 1, &wd, 0, NULL);
    }
    if (g_smpipe) vkDestroyPipeline(g_dev, g_smpipe, NULL), g_smpipe = VK_NULL_HANDLE;  // (a new format: rare)
    if (g_sbpipe) vkDestroyPipeline(g_dev, g_sbpipe, NULL), g_sbpipe = VK_NULL_HANDLE;
    VkFormat dfmt = VK_FORMAT_D32_SFLOAT;
    VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &fmt, dfmt, VK_FORMAT_UNDEFINED};
    VkShaderModule vs = module(k_mesh_vert, sizeof k_mesh_vert), fs = module(k_mesh_frag_scene, sizeof k_mesh_frag_scene);
    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"}};
    VkVertexInputBindingDescription vb = {0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
                                               {2, 0, VK_FORMAT_R32G32_SFLOAT, 24}};
    VkPipelineVertexInputStateCreateInfo mvi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vb, 3, va};
    VkPipelineVertexInputStateCreateInfo bvi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo mia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineInputAssemblyStateCreateInfo bia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo mds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    mds.depthTestEnable = mds.depthWriteEnable = VK_TRUE, mds.depthCompareOp = VK_COMPARE_OP_GREATER;  // (ours, reversed)
    VkPipelineDepthStencilStateCreateInfo bds = mds;  // (the plain balls write none: after the models, on top of them)
    bds.depthWriteEnable = VK_FALSE, bds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState mba = {VK_FALSE, 0, 0, 0, 0, 0, 0, 0xf};
    VkPipelineColorBlendAttachmentState bba = {VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
                                               VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
    VkPipelineColorBlendStateCreateInfo mcb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}, bcb;
    mcb.attachmentCount = 1, mcb.pAttachments = &mba;
    bcb = mcb, bcb.pAttachments = &bba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rci};
    pi.stageCount = 2, pi.pStages = st, pi.pVertexInputState = &mvi, pi.pInputAssemblyState = &mia, pi.pViewportState = &vp;
    pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &mcb, pi.pDynamicState = &ds;
    pi.pDepthStencilState = &mds, pi.layout = g_slayout;
    VkResult r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_smpipe) : VK_ERROR_INITIALIZATION_FAILED;
    if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
    if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    if (r == VK_SUCCESS) {
        vs = module(k_ball_vert, sizeof k_ball_vert), fs = module(k_ball_frag_scene, sizeof k_ball_frag_scene);
        st[0].module = vs, st[1].module = fs;
        pi.pVertexInputState = &bvi, pi.pInputAssemblyState = &bia, pi.pDepthStencilState = &bds, pi.pColorBlendState = &bcb;
        r = vs && fs ? vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pi, NULL, &g_sbpipe) : VK_ERROR_INITIALIZATION_FAILED;
        if (vs) vkDestroyShaderModule(g_dev, vs, NULL);
        if (fs) vkDestroyShaderModule(g_dev, fs, NULL);
    }
    if (r != VK_SUCCESS) { VLOG("draw: in the scene - no pipeline (%d): over the picture instead\n", (int)r); g_sfailed = true; return false; }
    g_sfmt = fmt;
    VLOG("draw: the belt's balls drawn in the scene, against its depth (the picture's format %d)\n", (int)fmt);
    return true;
}

static bool is_srgb(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return true;
    default: return false;
    }
}
static void full_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
static void to_general(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, uint32_t levels) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img,
                              {aspect, 0, levels, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
// the game's depth from its projection (column-major, as its per-view constants hold it): (a z + b) / -z; false: not a
// projection of that shape (then no depth test - logged once)
static bool depth_of_proj(const VrShot *s, float *a, float *b) {
    const float *P = s->proj;
    if (!s->has_proj) return false;
    if (fabsf(P[11] + 1) < 1e-3f && fabsf(P[15]) < 1e-3f && fabsf(P[3]) < 1e-3f && fabsf(P[7]) < 1e-3f) { *a = P[10], *b = P[14]; return true; }
    if (fabsf(P[14] + 1) < 1e-3f && fabsf(P[15]) < 1e-3f && fabsf(P[12]) < 1e-3f && fabsf(P[13]) < 1e-3f) { *a = P[10], *b = P[11]; return true; }  // (rows)
    return false;
}

// The depth layer's distances (vrmod.c): the game's stored depth d is a + b / distance (its projection, reversed or not,
// -1..1 stored as 0..1 or not) - the distance in meters of d = 0 and of d = 1 (INFINITY where it never gets there)
bool vr_depth_range(const VrShot *s, int minus_one, float *d0, float *d1) {
    float A, B;
    if (!depth_of_proj(s, &A, &B)) return false;
    float unit = s->unit > 0 ? s->unit : 1.0f;
    // ndc = (A z + B) / -z = -A + B / D (D: the distance ahead in the game's units); stored d = ndc, or (ndc + 1) / 2
    float a = -A, b = B / unit;  // (b per meter)
    if (minus_one) a = (a + 1) * 0.5f, b *= 0.5f;
    if (fabsf(b) < 1e-9f) return false;
    // d = a + b / D: D(d) = b / (d - a)
    *d0 = fabsf(a) < 1e-7f ? INFINITY : b / (0.0f - a);
    *d1 = fabsf(1.0f - a) < 1e-7f ? INFINITY : b / (1.0f - a);
    if (!(*d0 > 0) || !(*d1 > 0)) return false;  // (negative / NaN: not a projection this understands)
    return true;
}
uint32_t vr_mem_type(uint32_t bits, VkMemoryPropertyFlags want) { return mem_type(bits, want); }

bool vr_draw_balls_scene(const void *scene_draw, const VrShot *s) {
    const LarecompSceneDraw *sd = scene_draw;
    if (!s->valid || s->rx <= 0 || s->ry <= 0 || !sd->color_view || !sd->color_w || !sd->color_h) return false;
    VkCommandBuffer cb = sd->cb;
    VrBall balls[12];
    vr_belt_in_scene = true;  // (throw.c: the depth hides them behind your arm - no stopgap)
    int n = vr_belt_balls(s, balls, 12);
    vr_belt_in_scene = false;
    if (n <= 0) return true;  // (nothing to draw: done here all the same)
    if (!scene_objects(sd->color_format)) return false;
    uint32_t w = sd->color_w, h = sd->color_h;
    int di = -1;  // (our own depth, the picture's size)
    for (int i = 0; i < 8 && di < 0; i++) if (g_sdep[i].img && g_sdep[i].w == w && g_sdep[i].h == h) di = i;
    for (int i = 0; i < 8 && di < 0; i++)
        if (!g_sdep[i].img) {
            VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_D32_SFLOAT, {w, h, 1}, 1, 1,
                                    VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
            if (!own_image(&ii, VK_IMAGE_ASPECT_DEPTH_BIT, &g_sdep[i].img, &g_sdep[i].mem, &g_sdep[i].view)) { g_sdep[i].img = VK_NULL_HANDLE; break; }
            g_sdep[i].w = w, g_sdep[i].h = h, di = i;
        }
    if (di < 0) return false;  // (more picture sizes than ever expected: over the picture)
    Icon *ic[12];
    Icon *blank = icon(cb, 0, 0, false);
    if (!blank->ready) return false;
    Model *md[12];
    for (int i = 0; i < n; i++) {
        ic[i] = balls[i].species ? icon(cb, balls[i].species, balls[i].form, balls[i].shiny) : blank;
        md[i] = model(cb, balls[i].model);
    }
    // the game's depth: how its values come from distances
    float A = 0, B = 0, unit = s->unit > 0 ? s->unit : 1.0f;
    bool dok = sd->depth && sd->depth_view && depth_of_proj(s, &A, &B);
    {
        static int said;
        if (!said || (said == 1 && dok)) {
            said = dok ? 2 : 1;
            VLOG("draw: in the scene: picture %ux%u fmt %d, depth %ux%u fmt %d (%s), projection depth (%.4f z + %.4f) / -z, %.3f units a meter%s\n",
                 w, h, (int)sd->color_format, sd->depth_w, sd->depth_h, (int)sd->depth_format, sd->depth ? "the scene's" : "none",
                 A, B, unit, sd->origin_lower_left ? ", stored bottom row first" : "");
        }
    }
    VkDescriptorSet dset = g_sdset[g_sdnext++ & 15];
    if (dok) {
        VkDescriptorImageInfo dii = {g_snear, sd->depth_view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wd = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, dset, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii};
        vkUpdateDescriptorSets(g_dev, 1, &wd, 0, NULL);
    } else dset = g_savg_set;  // (unused - the flag says no depth: any valid set)
    // the picture shrunk (its light around each ball): 64 x 64, then its mips
    if (!g_avg.laid) to_general(cb, g_avg.img, VK_IMAGE_ASPECT_COLOR_BIT, AVG_MIPS), g_avg.laid = true;
    if (!g_sdep[di].laid) to_general(cb, g_sdep[di].img, VK_IMAGE_ASPECT_DEPTH_BIT, 1), g_sdep[di].laid = true;
    full_barrier(cb);
    VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)w, (int32_t)h, 1}},
                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {AVG_N, AVG_N, 1}}};
    vkCmdBlitImage(cb, sd->color, VK_IMAGE_LAYOUT_GENERAL, g_avg.img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
    for (uint32_t m = 1; m < AVG_MIPS; m++) {
        full_barrier(cb);
        int32_t a = AVG_N >> (m - 1), b = AVG_N >> m;
        VkImageBlit mb = {{VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1}, {{0, 0, 0}, {a, a, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1}, {{0, 0, 0}, {b, b, 1}}};
        vkCmdBlitImage(cb, g_avg.img, VK_IMAGE_LAYOUT_GENERAL, g_avg.img, VK_IMAGE_LAYOUT_GENERAL, 1, &mb, VK_FILTER_LINEAR);
    }
    full_barrier(cb);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, sd->color_view, VK_IMAGE_LAYOUT_GENERAL};
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, g_sdep[di].view, VK_IMAGE_LAYOUT_GENERAL};
    da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, da.clearValue.depthStencil.depth = 0.0f;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, {{0, 0}, {w, h}}, 1, 0, 1, &ca, &da, NULL};
    vkCmdBeginRendering(cb, &ri);
    // (stored bottom row first: the picture drawn upside down - a negative-height viewport)
    VkViewport v = sd->origin_lower_left ? (VkViewport){0, (float)h, (float)w, -(float)h, 0, 1} : (VkViewport){0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc = {{0, 0}, {w, h}};
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &sc);
    float fl = (is_srgb(sd->color_format) ? 0.0f : 1.0f) + (dok ? 2.0f : 0.0f) + (dok && sd->depth_minus_one ? 4.0f : 0.0f);
    float dz[4] = {A, B, unit, fl};
    static const float up[3] = {0, 1, 0};
    float ue[3];
    inv_rot(s->pose.q, up, ue);
    bool bound = false;
    for (int i = 0; i < n; i++) {  // (the models first)
        const VrBall *b = &balls[i];
        if (!md[i]) continue;
        float rel[3] = {b->p[0] - s->pose.p[0], b->p[1] - s->pose.p[1], b->p[2] - s->pose.p[2]}, c[3];
        inv_rot(s->pose.q, rel, c);
        if (-c[2] < b->r * 1.5f) continue;
        float Y[3] = {b->up[0], b->up[1], b->up[2]}, Z[3] = {b->face[0], b->face[1], b->face[2]};
        float X[3] = {Y[1] * Z[2] - Y[2] * Z[1], Y[2] * Z[0] - Y[0] * Z[2], Y[0] * Z[1] - Y[1] * Z[0]}, xe[3], ye[3], ze[3];
        float k = b->r / md[i]->radius;
        inv_rot(s->pose.q, X, xe), inv_rot(s->pose.q, Y, ye), inv_rot(s->pose.q, Z, ze);
        SMeshPush p = {{xe[0] * k, ye[0] * k, ze[0] * k, c[0]}, {xe[1] * k, ye[1] * k, ze[1] * k, c[1]}, {xe[2] * k, ye[2] * k, ze[2] * k, c[2]},
                       {s->rx, s->ry, 0.01f, 1.0f / (float)w}, {ue[0], ue[1], ue[2], 0},
                       {b->highlight, ic[i] != blank && (g_marks & 1) ? 1.0f : 0.0f, ic[i] != blank && ic[i]->has_paint && (g_marks & 2) ? 1.0f : 0.0f,
                        1.0f / (float)h},
                       {ic[i]->paint[0], ic[i]->paint[1], ic[i]->paint[2], 1}, {dz[0], dz[1], dz[2], dz[3]}};
        if (!bound) {
            bound = true;
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_smpipe);
            VkDescriptorSet sets2[2] = {dset, g_savg_set};
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_slayout, 2, 2, sets2, 0, NULL);
        }
        VkDescriptorSet sets[2] = {ic[i]->set, md[i]->alb.set};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_slayout, 0, 2, sets, 0, NULL);
        vkCmdPushConstants(cb, g_slayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cb, 0, 1, &md[i]->vb, &zero);
        vkCmdBindIndexBuffer(cb, md[i]->ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, md[i]->ni, 1, 0, 0, 0);
    }
    bool bbound = false;
    for (int i = 0; i < n; i++) {  // (the plain balls: no model for them)
        const VrBall *b = &balls[i];
        if (md[i]) continue;
        float rel[3] = {b->p[0] - s->pose.p[0], b->p[1] - s->pose.p[1], b->p[2] - s->pose.p[2]}, c[3], u[3], f[3];
        inv_rot(s->pose.q, rel, c);
        if (-c[2] < b->r * 1.5f) continue;
        inv_rot(s->pose.q, up, u);
        inv_rot(s->pose.q, b->face, f);
        if (!bbound) {
            bbound = true;
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_sbpipe);
            VkDescriptorSet sets2[3] = {blank->set, dset, g_savg_set};
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_slayout, 1, 3, sets2, 0, NULL);
        }
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_slayout, 0, 1, &ic[i]->set, 0, NULL);
        SBallPush p = {{c[0], c[1], c[2], b->r}, {u[0], u[1], u[2], ic[i] != blank ? 1.0f : 0.0f}, {f[0], f[1], f[2], b->highlight},
                       {s->rx, s->ry, 0, 0}, {b->top[0], b->top[1], b->top[2], 1}, {dz[0], dz[1], dz[2], dz[3]},
                       {1.0f / (float)w, 1.0f / (float)h, 0, 0}};
        vkCmdPushConstants(cb, g_slayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdDraw(cb, 4, 1, 0, 0);
    }
    vkCmdEndRendering(cb);
    return true;
}

// ---- the height menu (menu.c): its panel - menu.c's pixels in a texture, updated when they change - as a quad in the
// local space (the eye's view of it) or flat on the cinema screen, the pointer's dot on it, and the lasers
typedef struct { float c[4][4], color[4], misc[4], misc2[4]; } FlatPush;
static struct {
    bool ok, failed, laid_out;
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkDescriptorSet set;
    VkBuffer stage[4];
    VkDeviceMemory smem[4];
    void *map[4];
    int next;
    unsigned ver;
} g_mt;
static bool menu_texture(void) {
    if (g_mt.ok || g_mt.failed) return g_mt.ok;
    g_mt.failed = true;
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_SRGB,
                            {VR_MENU_TW, VR_MENU_TH, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkMemoryRequirements mr;
    if (vkCreateImage(g_dev, &ii, NULL, &g_mt.img) != VK_SUCCESS) return false;
    vkGetImageMemoryRequirements(g_dev, g_mt.img, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, &g_mt.mem) != VK_SUCCESS ||
        vkBindImageMemory(g_dev, g_mt.img, g_mt.mem, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, g_mt.img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_SRGB, {0},
                                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_dpool, 1, &g_dsl};
    if (vkCreateImageView(g_dev, &vi, NULL, &g_mt.view) != VK_SUCCESS || vkAllocateDescriptorSets(g_dev, &da, &g_mt.set) != VK_SUCCESS) return false;
    VkDescriptorImageInfo di = {g_samp, g_mt.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wd = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_mt.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di};
    vkUpdateDescriptorSets(g_dev, 1, &wd, 0, NULL);
    // (four staging buffers in turn: a frame or two still in flight may be copying from the last ones)
    for (int i = 0; i < 4; i++) {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)VR_MENU_TW * VR_MENU_TH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
        if (vkCreateBuffer(g_dev, &bi, NULL, &g_mt.stage[i]) != VK_SUCCESS) return false;
        vkGetBufferMemoryRequirements(g_dev, g_mt.stage[i], &mr);
        VkMemoryAllocateInfo sa = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
                                   mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        if (sa.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &sa, NULL, &g_mt.smem[i]) != VK_SUCCESS ||
            vkBindBufferMemory(g_dev, g_mt.stage[i], g_mt.smem[i], 0) != VK_SUCCESS ||
            vkMapMemory(g_dev, g_mt.smem[i], 0, VK_WHOLE_SIZE, 0, &g_mt.map[i]) != VK_SUCCESS) return false;
    }
    g_mt.failed = false, g_mt.ok = true;
    VLOG("draw: the height menu's panel (%ux%u)\n", VR_MENU_TW, VR_MENU_TH);
    return true;
}
// a point (local space) to the eye's clip space (perspective: its own w)
static void clip_of(const VrShot *s, const float p[3], float out[4]) {
    float rel[3] = {p[0] - s->pose.p[0], p[1] - s->pose.p[1], p[2] - s->pose.p[2]}, e[3];
    inv_rot(s->pose.q, rel, e);
    out[0] = e[0] / s->rx, out[1] = -e[1] / s->ry, out[2] = 0, out[3] = -e[2];
}
void vr_draw_menu(VkCommandBuffer cb, VkImage dst, VkFormat fmt, uint32_t w, uint32_t h, const VrShot *s) {
    VrMenuView mv;
    if (!vr_menu_view(&mv) || !mv.open || vr_menu_test_view() > 0) return;  // (a test's outside view: not where the eye is)
    bool tracked = s->valid && s->rx > 0 && s->ry > 0;
    if (mv.screen == tracked) return;  // (placed for the other kind of image: it moves there within a frame)
    if (!pipeline(fmt) || !g_fpipe || !menu_texture()) return;
    VkFramebuffer fb = framebuffer(dst, fmt, w, h);
    if (!fb) return;
    if (mv.ver != g_mt.ver) {  // (new pixels: copied in before the pass)
        int k = g_mt.next;
        unsigned v = vr_menu_pixels(g_mt.map[k], g_mt.ver);
        if (v != g_mt.ver) {
            g_mt.next = (k + 1) % 4, g_mt.ver = v;
            VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                                      g_mt.laid_out ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_mt.img,
                                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, NULL, 0, NULL, 1, &b);
            VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VR_MENU_TW, VR_MENU_TH, 1}};
            vkCmdCopyBufferToImage(cb, g_mt.stage[k], g_mt.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
            g_mt.laid_out = true;
        }
    }
    if (!g_mt.laid_out) return;
    FlatPush p = {{{0}}, {0.35f, 0.85f, 1.0f, 0.9f}, {0, mv.hit ? mv.hu : -1.0f, mv.hit ? mv.hv : -1.0f, 0.009f}, {mv.w / mv.h, 0, 0, 0}};
    for (int k = 0; k < 4; k++) {  // (the corners: top left, top right, bottom left, bottom right)
        float sx = (k & 1) ? 0.5f : -0.5f, sy = (k & 2) ? -0.5f : 0.5f, P[3];
        for (int i = 0; i < 3; i++) P[i] = mv.c[i] + mv.r[i] * sx * mv.w + mv.u[i] * sy * mv.h;
        if (tracked) clip_of(s, P, p.c[k]);
        else {
            float sw, sh, sd;
            vr_screen_rect(w, h, &sw, &sh, &sd);
            p.c[k][0] = P[0] / (sw * 0.5f), p.c[k][1] = -P[1] / (sh * 0.5f), p.c[k][2] = 0, p.c[k][3] = 1;
        }
    }
    {
        static int said;
        if (!said++)
            VLOG("draw: menu %s, corners %.2f %.2f %.2f %.2f / %.2f %.2f %.2f %.2f, eye at %.2f %.2f %.2f, panel at %.2f %.2f %.2f\n",
                 tracked ? "in the eye" : "on the screen", p.c[0][0], p.c[0][1], p.c[0][2], p.c[0][3], p.c[3][0], p.c[3][1], p.c[3][2], p.c[3][3],
                 s->pose.p[0], s->pose.p[1], s->pose.p[2], mv.c[0], mv.c[1], mv.c[2]);
    }
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkClearValue clear[2] = {{{{0, 0, 0, 0}}}, {.depthStencil = {0.0f, 0}}};
    VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, g_rp, fb, {{0, 0}, {w, h}}, 2, clear};
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_fpipe);
    VkViewport vp = {0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc = {{0, 0}, {w, h}};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_layout, 0, 1, &g_mt.set, 0, NULL);
    vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(cb, 4, 1, 0, 0);
    if (tracked && mv.ray) {  // (the laser: a ribbon facing the eye, from the controller to the panel - or a metre and a half out)
        float a[3], ea[3], eb[3];
        float ra[3] = {mv.ro[0] - s->pose.p[0], mv.ro[1] - s->pose.p[1], mv.ro[2] - s->pose.p[2]};
        float rb2[3] = {mv.re[0] - s->pose.p[0], mv.re[1] - s->pose.p[1], mv.re[2] - s->pose.p[2]};
        inv_rot(s->pose.q, ra, ea), inv_rot(s->pose.q, rb2, eb);
        const float zn = -0.02f;  // (cut where it passes behind the eye)
        if (ea[2] < zn || eb[2] < zn) {
            if (ea[2] > zn) { float t = (zn - eb[2]) / (ea[2] - eb[2]); for (int i = 0; i < 3; i++) ea[i] = eb[i] + (ea[i] - eb[i]) * t; }
            if (eb[2] > zn) { float t = (zn - ea[2]) / (eb[2] - ea[2]); for (int i = 0; i < 3; i++) eb[i] = ea[i] + (eb[i] - ea[i]) * t; }
            float d[3] = {eb[0] - ea[0], eb[1] - ea[1], eb[2] - ea[2]}, m[3] = {(ea[0] + eb[0]) / 2, (ea[1] + eb[1]) / 2, (ea[2] + eb[2]) / 2};
            float sd[3] = {d[1] * m[2] - d[2] * m[1], d[2] * m[0] - d[0] * m[2], d[0] * m[1] - d[1] * m[0]};
            float sl = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
            if (sl > 1e-7f) {
                for (int i = 0; i < 3; i++) sd[i] /= sl;
                const float wa = 0.004f, wb = 0.003f;
                for (int k = 0; k < 4; k++) {
                    const float *e0 = (k & 2) ? eb : ea;
                    float wd = ((k & 2) ? wb : wa) * ((k & 1) ? 1.0f : -1.0f);
                    for (int i = 0; i < 3; i++) a[i] = e0[i] + sd[i] * wd;
                    p.c[k][0] = a[0] / s->rx, p.c[k][1] = -a[1] / s->ry, p.c[k][2] = 0, p.c[k][3] = -a[2];
                }
                p.misc[0] = 1;
                vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
                vkCmdDraw(cb, 4, 1, 0, 0);
            }
        }
    }
    vkCmdEndRenderPass(cb);
}

// ---- the test shot (LEGENDSVR_SC_SHOT): dst copied to a host buffer on this frame's commands, written once submitted
static VkBuffer g_rb;
static VkDeviceMemory g_rbm;
static uint32_t g_rbw, g_rbh;
static bool g_rb_pending;
static long g_shot_at;  // (the present being written; several shots (LEGENDSVR_SC_SHOT=<a>,<b>,..): legendsvr_eye_<a>.ppm...)
static int g_nshots;
static char g_shot_name[160];  // (a pose sweep's shot: its file name)
void vr_draw_shot(VkCommandBuffer cb, VkImage dst, uint32_t w, uint32_t h, uint64_t present) {
    static long want[64];
    static int nwant = -1, next;
    if (nwant < 0) {
        nwant = 0;
        for (const char *e = getenv("LEGENDSVR_SC_SHOT"); e && *e && nwant < 64;) {
            char *end;
            long v = strtol(e, &end, 10);
            if (end == e) break;
            if (v > 0) want[nwant++] = v;
            e = *end == ',' ? end + 1 : end;
        }
        g_nshots = nwant;
    }
    if (g_rb_pending || !g_dev) return;
    g_shot_name[0] = 0;
    if (next < nwant && (long)present >= want[next]) g_shot_at = want[next++];  // (the first present at or after it)
    else if (!vr_sweep_shot(present, g_shot_name, sizeof g_shot_name) &&  // (LEGENDSVR_TEST_POSES' shots)
             !vr_menu_shot(present, g_shot_name, sizeof g_shot_name)) return;  // (LEGENDSVR_TEST_MENU's)
    if (g_rb && (g_rbw != w || g_rbh != h)) {  // (the image's size changed - cinema mode's 16:9 and back: a new buffer)
        vkDestroyBuffer(g_dev, g_rb, NULL), vkFreeMemory(g_dev, g_rbm, NULL);
        g_rb = VK_NULL_HANDLE, g_rbm = VK_NULL_HANDLE;
    }
    if (!g_rb) {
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
        if (t == mp.memoryTypeCount || vkAllocateMemory(g_dev, &ai, NULL, &g_rbm) != VK_SUCCESS) { vkDestroyBuffer(g_dev, g_rb, NULL), g_rb = VK_NULL_HANDLE; return; }
        vkBindBufferMemory(g_dev, g_rb, g_rbm, 0);
    }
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
    if (g_shot_name[0]) snprintf(path, sizeof path, "%s/%s", root && *root ? root : ".", g_shot_name);
    else if (g_nshots > 1) snprintf(path, sizeof path, "%s/legendsvr_eye_%ld.ppm", root && *root ? root : ".", g_shot_at);
    else snprintf(path, sizeof path, "%s/legendsvr_eye.ppm", root && *root ? root : ".");
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%u %u\n255\n", g_rbw, g_rbh);
        const uint8_t *px = m;
        uint8_t *row = malloc((size_t)g_rbw * 3);  // (RGBA; a BGRA image's red and blue swap)
        for (uint32_t y = 0; row && y < g_rbh; y++) {
            for (uint32_t x = 0; x < g_rbw; x++) memcpy(row + x * 3, px + ((size_t)y * g_rbw + x) * 4, 3);
            fwrite(row, 1, (size_t)g_rbw * 3, f);
        }
        free(row);
        fclose(f);
        VLOG("draw: the headset's eye 0 written to %s\n", path);
    }
    vkUnmapMemory(g_dev, g_rbm);
}

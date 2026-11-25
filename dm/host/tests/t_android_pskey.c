// The pipeline store's keys (dm/gfx/vk_android/vka_pskey.h): a hash of what a pipeline's create info says, with each handle replaced by a stable hash of what it names
#include "../../gfx/vk_android/vka_pskey.h"
#include <stdio.h>
#include <string.h>
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// Handles of two runs: the numbers differ, what they name is the same (the resolver maps both runs' handles to the same content hash)
static uint64_t res(void *ctx, int kind, uint64_t h) {
    (void)ctx;
    if (kind == VKPSK_MODULE) return h == 0x1000 || h == 0x9000 ? 0xAAAA : h == 0x2000 || h == 0xA000 ? 0xBBBB : h == 0x3000 ? 0xCCCC : 0;
    if (kind == VKPSK_LAYOUT) return h == 0x10 || h == 0x90 ? 0x5555 : h == 0x20 ? 0x6666 : 0;
    return 0;
}

typedef struct {
    VkPipelineShaderStageCreateInfo ss[2]; VkPipelineVertexInputStateCreateInfo vi; VkVertexInputAttributeDescription va[2]; VkVertexInputBindingDescription vb;
    VkPipelineInputAssemblyStateCreateInfo ia; VkPipelineViewportStateCreateInfo vp; VkPipelineRasterizationStateCreateInfo rs; VkPipelineMultisampleStateCreateInfo ms;
    VkPipelineDepthStencilStateCreateInfo ds; VkPipelineColorBlendAttachmentState cb; VkPipelineColorBlendStateCreateInfo bs; VkDynamicState dyn[3];
    VkPipelineDynamicStateCreateInfo dy; VkFormat cf; VkPipelineRenderingCreateInfo ri; VkSpecializationMapEntry me; uint32_t spec_val; VkSpecializationInfo spec;
    VkGraphicsPipelineCreateInfo ci;
} gp;
static void gp_fill(gp *g, uint64_t vs, uint64_t fs, uint64_t layout) {
    memset(g, 0, sizeof *g);
    g->me = (VkSpecializationMapEntry){0, 0, 4}; g->spec_val = 1; g->spec = (VkSpecializationInfo){1, &g->me, 4, &g->spec_val};
    g->ss[0] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = (VkShaderModule)(uintptr_t)vs, .pName = "main", .pSpecializationInfo = &g->spec};
    g->ss[1] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = (VkShaderModule)(uintptr_t)fs, .pName = "main"};
    g->vb = (VkVertexInputBindingDescription){0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
    g->va[0] = (VkVertexInputAttributeDescription){0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}; g->va[1] = (VkVertexInputAttributeDescription){1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12};
    g->vi = (VkPipelineVertexInputStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &g->vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = g->va};
    g->ia = (VkPipelineInputAssemblyStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    g->vp = (VkPipelineViewportStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    g->rs = (VkPipelineRasterizationStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_BACK_BIT, .lineWidth = 1.0f};
    g->ms = (VkPipelineMultisampleStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    g->ds = (VkPipelineDepthStencilStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthWriteEnable = 1, .depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL};
    g->cb = (VkPipelineColorBlendAttachmentState){.blendEnable = 1, .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorWriteMask = 0xf};
    g->bs = (VkPipelineColorBlendStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &g->cb};
    g->dyn[0] = VK_DYNAMIC_STATE_VIEWPORT; g->dyn[1] = VK_DYNAMIC_STATE_SCISSOR; g->dyn[2] = VK_DYNAMIC_STATE_CULL_MODE;
    g->dy = (VkPipelineDynamicStateCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 3, .pDynamicStates = g->dyn};
    g->cf = VK_FORMAT_B8G8R8A8_UNORM;
    g->ri = (VkPipelineRenderingCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &g->cf, .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT};
    g->ci = (VkGraphicsPipelineCreateInfo){VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &g->ri, .stageCount = 2, .pStages = g->ss, .pVertexInputState = &g->vi,
        .pInputAssemblyState = &g->ia, .pViewportState = &g->vp, .pRasterizationState = &g->rs, .pMultisampleState = &g->ms, .pDepthStencilState = &g->ds,
        .pColorBlendState = &g->bs, .pDynamicState = &g->dy, .layout = (VkPipelineLayout)(uintptr_t)layout};
}
static uint64_t key(const gp *g) { return vkpsk_graphics(&g->ci, res, NULL); }

int main(void) {
    gp a, b;
    gp_fill(&a, 0x1000, 0x2000, 0x10); uint64_t k0 = key(&a);
    CHECK(k0 != 0, "a pipeline of known parts has a key");
    gp_fill(&b, 0x9000, 0xA000, 0x90);
    CHECK(key(&b) == k0, "the same pipeline in another run (other handles naming the same shaders and layout) has the same key");

    // every part that changes the compiled pipeline changes the key
    gp_fill(&b, 0x1000, 0x3000, 0x10); CHECK(key(&b) != k0, "another fragment shader");
    gp_fill(&b, 0x1000, 0x2000, 0x20); CHECK(key(&b) != k0, "another layout");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.spec_val = 0; CHECK(key(&b) != k0, "another specialization constant");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ss[1].pName = "main2"; CHECK(key(&b) != k0, "another entry point");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.cb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE; CHECK(key(&b) != k0, "another blend factor");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.cf = VK_FORMAT_R16G16B16A16_SFLOAT; CHECK(key(&b) != k0, "another colour format");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.va[1].format = VK_FORMAT_R8G8B8A8_UINT; CHECK(key(&b) != k0, "another vertex attribute format");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; CHECK(key(&b) != k0, "another topology");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ds.depthCompareOp = VK_COMPARE_OP_LESS; CHECK(key(&b) != k0, "another depth test");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.dy.dynamicStateCount = 2; CHECK(key(&b) != k0, "other dynamic states");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ms.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT; CHECK(key(&b) != k0, "another sample count");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.rs.polygonMode = VK_POLYGON_MODE_LINE; CHECK(key(&b) != k0, "another polygon mode");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ci.flags |= VK_PIPELINE_CREATE_LIBRARY_BIT_KHR; CHECK(key(&b) != k0, "a library instead of a pipeline");
    { gp_fill(&b, 0x1000, 0x2000, 0x10); VkGraphicsPipelineLibraryCreateInfoEXT li = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, .pNext = b.ci.pNext, .flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT};
      b.ci.pNext = &li; uint64_t kl = key(&b); li.flags = VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT; CHECK(kl && key(&b) != kl && kl != k0, "each library part has its own key"); }
    { gp_fill(&b, 0x1000, 0x2000, 0x10); VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sg = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, .requiredSubgroupSize = 64};
      b.ss[0].pNext = &sg; CHECK(key(&b) != k0 && key(&b) != 0, "a pinned subgroup size"); }

    // what does not change the compiled pipeline leaves the key alone: a cache-only try, creation feedback, an unused viewport pointer
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ci.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT; CHECK(key(&b) == k0, "the cache-only try has the pipeline's key");
    { gp_fill(&b, 0x1000, 0x2000, 0x10); VkPipelineCreationFeedback f = {0}; VkPipelineCreationFeedbackCreateInfo fb = {VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, .pNext = b.ci.pNext, .pPipelineCreationFeedback = &f};
      b.ci.pNext = &fb; CHECK(key(&b) == k0, "creation feedback is not part of the key"); }

    // what the key cannot name makes no key (0: the pipeline is made without the store), never a key that could match another pipeline
    gp_fill(&b, 0x7777, 0x2000, 0x10); CHECK(key(&b) == 0, "a shader module the resolver does not know");
    gp_fill(&b, 0x1000, 0x2000, 0x10); b.ci.renderPass = (VkRenderPass)(uintptr_t)0x42; CHECK(key(&b) == 0, "a classic render pass");
    { gp_fill(&b, 0x1000, 0x2000, 0x10); VkBaseInStructure odd = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_KHR, NULL}; b.rs.pNext = &odd; CHECK(key(&b) == 0, "a structure the key does not hash"); }
    { gp_fill(&b, 0x1000, 0x2000, 0x10); VkPipeline libs[1] = {(VkPipeline)(uintptr_t)0x55}; VkPipelineLibraryCreateInfoKHR l = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, .pNext = b.ci.pNext, .libraryCount = 1, .pLibraries = libs};
      b.ci.pNext = &l; CHECK(key(&b) == 0, "a link of libraries"); }

    // compute: the stage and the layout
    VkComputePipelineCreateInfo c = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = (VkShaderModule)(uintptr_t)0x1000, .pName = "main"}, .layout = (VkPipelineLayout)(uintptr_t)0x10};
    uint64_t kc = vkpsk_compute(&c, res, NULL);
    c.stage.module = (VkShaderModule)(uintptr_t)0x9000; c.layout = (VkPipelineLayout)(uintptr_t)0x90;
    CHECK(kc && vkpsk_compute(&c, res, NULL) == kc && kc != k0, "a compute pipeline's key: the same in another run, not a graphics key");
    c.flags = VK_PIPELINE_CREATE_DISPATCH_BASE_BIT; CHECK(vkpsk_compute(&c, res, NULL) != kc, "compute flags that change it");

    // the content hashes the resolver hands out: SPIR-V bytes and a layout's parts
    uint32_t spv1[4] = {0x07230203, 1, 2, 3}, spv2[4] = {0x07230203, 1, 2, 4};
    CHECK(vkpsk_bytes(spv1, sizeof spv1) != vkpsk_bytes(spv2, sizeof spv2) && vkpsk_bytes(spv1, sizeof spv1) == vkpsk_bytes(spv1, sizeof spv1) && vkpsk_bytes(spv1, sizeof spv1), "SPIR-V content hashes");
    printf("t_android_pskey: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}

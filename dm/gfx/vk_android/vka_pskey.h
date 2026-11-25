// The pipeline store's keys (vka_pstore.h, vka_dev.c): a hash of everything a pipeline's create info says, with each handle in it replaced by a stable hash of what
// it names (a shader module by its SPIR-V, a pipeline layout by its sets and push constants), so the same pipeline has the same key in every run. A part the key
// cannot name (a structure it does not hash, a handle the resolver does not know, a classic render pass, a link of libraries) makes no key (0): that pipeline is made
// as before, without the store. A key that missed a part would not make a wrong pipeline: the driver checks each cache object by its own hash and compiles on a
// mismatch (vka_dev.c then puts the new blob), so a key's flaw costs a compile, never the picture.
// Fields are hashed one by one (never a struct's raw bytes: padding), counts before their arrays. Free of the device so the host's unit test
// (dm/host/tests/t_android_pskey.c) checks it.
#pragma once
#include <stdint.h>
#include <string.h>
#include <vulkan/vulkan_core.h>

enum { VKPSK_MODULE = 1, VKPSK_LAYOUT = 2 };
// The resolver: a handle's stable content hash; 0 = not known (no key)
typedef uint64_t (*vkpsk_res)(void *ctx, int kind, uint64_t handle);

typedef struct { uint64_t h; int bad; vkpsk_res res; void *ctx; } vkpsk;
static inline void vkpsk_u64(vkpsk *k, uint64_t v) { for (int i = 0; i < 8; i++) { k->h ^= (uint8_t)(v >> (8 * i)); k->h *= 1099511628211ull; } }
static inline void vkpsk_u32(vkpsk *k, uint32_t v) { vkpsk_u64(k, v); }
static inline void vkpsk_f32(vkpsk *k, float f) { uint32_t u; memcpy(&u, &f, 4); vkpsk_u64(k, u); }
static inline void vkpsk_mem(vkpsk *k, const void *p, size_t n) { vkpsk_u64(k, n); const uint8_t *b = p; for (size_t i = 0; i < n; i++) { k->h ^= b[i]; k->h *= 1099511628211ull; } }
static inline void vkpsk_str(vkpsk *k, const char *s) { vkpsk_mem(k, s ? s : "", s ? strlen(s) : 0); }
static inline void vkpsk_handle(vkpsk *k, int kind, uint64_t h, int null_ok) {   // a handle as the hash of what it names; null: allowed only where the API allows it
    if (!h) { if (!null_ok) k->bad = 1; vkpsk_u64(k, 0); return; }
    uint64_t c = k->res ? k->res(k->ctx, kind, h) : 0;
    if (!c) k->bad = 1;
    vkpsk_u64(k, c);
}
// A content hash of bytes (a module's SPIR-V, a layout's parts as the registry lays them out): never 0
static inline uint64_t vkpsk_bytes(const void *p, size_t n) { vkpsk k = {1469598103934665603ull, 0, 0, 0}; vkpsk_mem(&k, p, n); return k.h ? k.h : 1; }

// A pNext chain where only the listed structure types may appear (creation feedback is skipped everywhere: it changes nothing made); anything else is bad
static inline const VkBaseInStructure *vkpsk_next(vkpsk *k, const void *p, const VkStructureType *ok, int nok) {
    for (const VkBaseInStructure *s = p; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO) continue;
        int found = 0; for (int i = 0; i < nok; i++) found |= s->sType == ok[i];
        if (!found) { k->bad = 1; return NULL; }
    }
    return p;
}
static inline void vkpsk_stage(vkpsk *k, const VkPipelineShaderStageCreateInfo *s) {
    static const VkStructureType ok[] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
    vkpsk_u32(k, s->flags); vkpsk_u32(k, s->stage); vkpsk_handle(k, VKPSK_MODULE, (uint64_t)(uintptr_t)s->module, 0); vkpsk_str(k, s->pName);
    const VkSpecializationInfo *sp = s->pSpecializationInfo;
    vkpsk_u32(k, sp ? sp->mapEntryCount : 0xffffffffu);
    if (sp) { for (uint32_t i = 0; i < sp->mapEntryCount; i++) { vkpsk_u32(k, sp->pMapEntries[i].constantID); vkpsk_u32(k, sp->pMapEntries[i].offset); vkpsk_u64(k, sp->pMapEntries[i].size); }
              vkpsk_mem(k, sp->pData, sp->dataSize); }
    vkpsk_next(k, s->pNext, ok, 1);
    for (const VkBaseInStructure *n = s->pNext; n && !k->bad; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO) { vkpsk_u32(k, 0x5367); vkpsk_u32(k, ((const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo *)n)->requiredSubgroupSize); }
}
static inline void vkpsk_stencil(vkpsk *k, const VkStencilOpState *s) {
    vkpsk_u32(k, s->failOp); vkpsk_u32(k, s->passOp); vkpsk_u32(k, s->depthFailOp); vkpsk_u32(k, s->compareOp); vkpsk_u32(k, s->compareMask); vkpsk_u32(k, s->writeMask); vkpsk_u32(k, s->reference);
}
// The key of a graphics pipeline (a whole one or a library part); 0 = none (made without the store)
static inline uint64_t vkpsk_graphics(const VkGraphicsPipelineCreateInfo *ci, vkpsk_res res, void *ctx) {
    vkpsk k = {1469598103934665603ull, 0, res, ctx};
    vkpsk_u32(&k, 0x47465831);   // "GFX1"
    vkpsk_u32(&k, ci->flags & ~(VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT | VK_PIPELINE_CREATE_EARLY_RETURN_ON_FAILURE_BIT));
    static const VkStructureType ok_ci[] = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
    vkpsk_next(&k, ci->pNext, ok_ci, 2);
    for (const VkBaseInStructure *n = ci->pNext; n && !k.bad; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) {
            const VkPipelineRenderingCreateInfo *r = (const void *)n;
            vkpsk_u32(&k, 0x52494e46); vkpsk_u32(&k, r->viewMask); vkpsk_u32(&k, r->colorAttachmentCount);
            for (uint32_t i = 0; i < r->colorAttachmentCount; i++) vkpsk_u32(&k, r->pColorAttachmentFormats ? r->pColorAttachmentFormats[i] : 0);
            vkpsk_u32(&k, r->depthAttachmentFormat); vkpsk_u32(&k, r->stencilAttachmentFormat);
        } else if (n->sType == VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT) { vkpsk_u32(&k, 0x4c494246); vkpsk_u32(&k, ((const VkGraphicsPipelineLibraryCreateInfoEXT *)n)->flags); }
    }
    if (ci->renderPass) k.bad = 1;   // a classic render pass: not named here (Qualcomm's classic render pass path makes its pipelines without the store)
    vkpsk_u32(&k, ci->subpass);
    vkpsk_u32(&k, ci->stageCount);
    for (uint32_t i = 0; i < ci->stageCount && !k.bad; i++) vkpsk_stage(&k, &ci->pStages[i]);
    static const VkStructureType ok_div[] = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO};
    const VkPipelineVertexInputStateCreateInfo *vi = ci->pVertexInputState;
    vkpsk_u32(&k, vi ? 1 : 0);
    if (vi) {
        vkpsk_u32(&k, vi->vertexBindingDescriptionCount);
        for (uint32_t i = 0; i < vi->vertexBindingDescriptionCount; i++) { vkpsk_u32(&k, vi->pVertexBindingDescriptions[i].binding); vkpsk_u32(&k, vi->pVertexBindingDescriptions[i].stride); vkpsk_u32(&k, vi->pVertexBindingDescriptions[i].inputRate); }
        vkpsk_u32(&k, vi->vertexAttributeDescriptionCount);
        for (uint32_t i = 0; i < vi->vertexAttributeDescriptionCount; i++) { const VkVertexInputAttributeDescription *a = &vi->pVertexAttributeDescriptions[i]; vkpsk_u32(&k, a->location); vkpsk_u32(&k, a->binding); vkpsk_u32(&k, a->format); vkpsk_u32(&k, a->offset); }
        vkpsk_next(&k, vi->pNext, ok_div, 1);
        for (const VkBaseInStructure *n = vi->pNext; n && !k.bad; n = n->pNext) {
            const VkPipelineVertexInputDivisorStateCreateInfo *d = (const void *)n;
            vkpsk_u32(&k, d->vertexBindingDivisorCount); for (uint32_t i = 0; i < d->vertexBindingDivisorCount; i++) { vkpsk_u32(&k, d->pVertexBindingDivisors[i].binding); vkpsk_u32(&k, d->pVertexBindingDivisors[i].divisor); }
        }
    }
    const VkPipelineInputAssemblyStateCreateInfo *ia = ci->pInputAssemblyState;
    vkpsk_u32(&k, ia ? 1 : 0); if (ia) { vkpsk_u32(&k, ia->topology); vkpsk_u32(&k, ia->primitiveRestartEnable); if (ia->pNext) k.bad = 1; }
    const VkPipelineTessellationStateCreateInfo *ts = ci->pTessellationState;
    vkpsk_u32(&k, ts ? 1 : 0); if (ts) { vkpsk_u32(&k, ts->patchControlPoints); if (ts->pNext) k.bad = 1; }
    const VkPipelineViewportStateCreateInfo *vp = ci->pViewportState;
    vkpsk_u32(&k, vp ? 1 : 0);
    if (vp) { vkpsk_u32(&k, vp->viewportCount); vkpsk_u32(&k, vp->scissorCount);
              if (vp->pViewports) for (uint32_t i = 0; i < vp->viewportCount; i++) { vkpsk_f32(&k, vp->pViewports[i].x); vkpsk_f32(&k, vp->pViewports[i].y); vkpsk_f32(&k, vp->pViewports[i].width); vkpsk_f32(&k, vp->pViewports[i].height); vkpsk_f32(&k, vp->pViewports[i].minDepth); vkpsk_f32(&k, vp->pViewports[i].maxDepth); }
              if (vp->pScissors) for (uint32_t i = 0; i < vp->scissorCount; i++) { vkpsk_u32(&k, (uint32_t)vp->pScissors[i].offset.x); vkpsk_u32(&k, (uint32_t)vp->pScissors[i].offset.y); vkpsk_u32(&k, vp->pScissors[i].extent.width); vkpsk_u32(&k, vp->pScissors[i].extent.height); }
              if (vp->pNext) k.bad = 1; }
    const VkPipelineRasterizationStateCreateInfo *rs = ci->pRasterizationState;
    vkpsk_u32(&k, rs ? 1 : 0);
    if (rs) { vkpsk_u32(&k, rs->depthClampEnable); vkpsk_u32(&k, rs->rasterizerDiscardEnable); vkpsk_u32(&k, rs->polygonMode); vkpsk_u32(&k, rs->cullMode); vkpsk_u32(&k, rs->frontFace);
              vkpsk_u32(&k, rs->depthBiasEnable); vkpsk_f32(&k, rs->depthBiasConstantFactor); vkpsk_f32(&k, rs->depthBiasClamp); vkpsk_f32(&k, rs->depthBiasSlopeFactor); vkpsk_f32(&k, rs->lineWidth);
              if (rs->pNext) k.bad = 1; }
    const VkPipelineMultisampleStateCreateInfo *ms = ci->pMultisampleState;
    vkpsk_u32(&k, ms ? 1 : 0);
    if (ms) { vkpsk_u32(&k, ms->rasterizationSamples); vkpsk_u32(&k, ms->sampleShadingEnable); vkpsk_f32(&k, ms->minSampleShading); vkpsk_u32(&k, ms->alphaToCoverageEnable); vkpsk_u32(&k, ms->alphaToOneEnable);
              vkpsk_u32(&k, ms->pSampleMask ? 1 : 0); if (ms->pSampleMask) for (uint32_t i = 0; i < (ms->rasterizationSamples + 31u) / 32u; i++) vkpsk_u32(&k, ms->pSampleMask[i]);
              if (ms->pNext) k.bad = 1; }
    const VkPipelineDepthStencilStateCreateInfo *ds = ci->pDepthStencilState;
    vkpsk_u32(&k, ds ? 1 : 0);
    if (ds) { vkpsk_u32(&k, ds->flags); vkpsk_u32(&k, ds->depthTestEnable); vkpsk_u32(&k, ds->depthWriteEnable); vkpsk_u32(&k, ds->depthCompareOp); vkpsk_u32(&k, ds->depthBoundsTestEnable); vkpsk_u32(&k, ds->stencilTestEnable);
              vkpsk_stencil(&k, &ds->front); vkpsk_stencil(&k, &ds->back); vkpsk_f32(&k, ds->minDepthBounds); vkpsk_f32(&k, ds->maxDepthBounds); if (ds->pNext) k.bad = 1; }
    const VkPipelineColorBlendStateCreateInfo *bs = ci->pColorBlendState;
    vkpsk_u32(&k, bs ? 1 : 0);
    if (bs) { vkpsk_u32(&k, bs->flags); vkpsk_u32(&k, bs->logicOpEnable); vkpsk_u32(&k, bs->logicOp); vkpsk_u32(&k, bs->attachmentCount);
              for (uint32_t i = 0; bs->pAttachments && i < bs->attachmentCount; i++) { const VkPipelineColorBlendAttachmentState *a = &bs->pAttachments[i];
                  vkpsk_u32(&k, a->blendEnable); vkpsk_u32(&k, a->srcColorBlendFactor); vkpsk_u32(&k, a->dstColorBlendFactor); vkpsk_u32(&k, a->colorBlendOp);
                  vkpsk_u32(&k, a->srcAlphaBlendFactor); vkpsk_u32(&k, a->dstAlphaBlendFactor); vkpsk_u32(&k, a->alphaBlendOp); vkpsk_u32(&k, a->colorWriteMask); }
              for (int i = 0; i < 4; i++) vkpsk_f32(&k, bs->blendConstants[i]);
              if (bs->pNext) k.bad = 1; }
    const VkPipelineDynamicStateCreateInfo *dy = ci->pDynamicState;
    vkpsk_u32(&k, dy ? dy->dynamicStateCount : 0xffffffffu);
    if (dy) { for (uint32_t i = 0; i < dy->dynamicStateCount; i++) vkpsk_u32(&k, dy->pDynamicStates[i]); if (dy->pNext) k.bad = 1; }
    vkpsk_handle(&k, VKPSK_LAYOUT, (uint64_t)(uintptr_t)ci->layout, 1);
    return k.bad ? 0 : k.h ? k.h : 1;
}
// The key of a compute pipeline; 0 = none
static inline uint64_t vkpsk_compute(const VkComputePipelineCreateInfo *ci, vkpsk_res res, void *ctx) {
    vkpsk k = {1469598103934665603ull, 0, res, ctx};
    vkpsk_u32(&k, 0x43505531);   // "CPU1" (compute)
    vkpsk_u32(&k, ci->flags & ~(VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT | VK_PIPELINE_CREATE_EARLY_RETURN_ON_FAILURE_BIT));
    vkpsk_next(&k, ci->pNext, NULL, 0);
    vkpsk_stage(&k, &ci->stage);
    vkpsk_handle(&k, VKPSK_LAYOUT, (uint64_t)(uintptr_t)ci->layout, 0);
    return k.bad ? 0 : k.h ? k.h : 1;
}

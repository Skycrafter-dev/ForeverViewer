// Vulkan on WebGPU: command pools, command buffers and command recording.
#include "vk/vkweb_commands.h"

#include <algorithm>
#include <cstdio>

using namespace vkweb;

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo *,
                                                   const VkAllocationCallbacks *, VkCommandPool *pool) {
    *pool = new VkCommandPool_T;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool pool, const VkAllocationCallbacks *) {
    if (pool == nullptr) return;
    for (VkCommandBuffer_T *buffer : pool->buffers) delete buffer;
    delete pool;
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(VkDevice, VkCommandPool pool, VkCommandPoolResetFlags) {
    for (VkCommandBuffer_T *buffer : pool->buffers) buffer->Reset();
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *info,
                                                        VkCommandBuffer *buffers) {
    for (std::uint32_t i = 0; i < info->commandBufferCount; ++i) {
        auto *buffer = new VkCommandBuffer_T;
        buffer->pool = info->commandPool;
        buffer->level = info->level;
        info->commandPool->buffers.push_back(buffer);
        buffers[i] = buffer;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice, VkCommandPool pool, std::uint32_t count,
                                                const VkCommandBuffer *buffers) {
    for (std::uint32_t i = 0; i < count; ++i) {
        if (buffers[i] == nullptr) continue;
        pool->buffers.erase(std::remove(pool->buffers.begin(), pool->buffers.end(), buffers[i]), pool->buffers.end());
        delete buffers[i];
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer buffer, const VkCommandBufferBeginInfo *) {
    buffer->Reset();
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(VkCommandBuffer buffer, VkCommandBufferResetFlags) {
    buffer->Reset();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    Command &c = cmd->Add(Cmd::BindPipeline);
    c.u[0] = point;
    c.p[0] = pipeline;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                                   VkPipelineLayout layout, std::uint32_t firstSet,
                                                   std::uint32_t setCount, const VkDescriptorSet *sets,
                                                   std::uint32_t dynamicCount, const std::uint32_t *dynamic) {
    Command &c = cmd->Add(Cmd::BindSets);
    c.u[0] = point;
    c.u[1] = firstSet;
    c.u[2] = setCount;
    c.u[3] = dynamicCount;
    c.p[0] = layout;
    // Sets, then dynamic offsets, as pointer-sized words.
    std::vector<std::uint64_t> words;
    for (std::uint32_t i = 0; i < setCount; ++i) words.push_back(reinterpret_cast<std::uintptr_t>(sets[i]));
    for (std::uint32_t i = 0; i < dynamicCount; ++i) words.push_back(dynamic[i]);
    cmd->Attach(c, words.data(), words.size());
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSetKHR(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                                     VkPipelineLayout layout, std::uint32_t set,
                                                     std::uint32_t writeCount, const VkWriteDescriptorSet *writes) {
    Command &c = cmd->Add(Cmd::PushSet);
    c.u[0] = point;
    c.u[1] = set;
    c.p[0] = layout;
    std::vector<PushedDescriptor> pushed;
    for (std::uint32_t i = 0; i < writeCount; ++i) {
        for (std::uint32_t k = 0; k < writes[i].descriptorCount; ++k) {
            pushed.push_back({writes[i].dstBinding, writes[i].dstArrayElement + k, ToDescriptor(writes[i], k)});
        }
    }
    cmd->Attach(c, pushed.data(), pushed.size());
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSet(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                                  VkPipelineLayout layout, std::uint32_t set, std::uint32_t count,
                                                  const VkWriteDescriptorSet *writes) {
    vkCmdPushDescriptorSetKHR(cmd, point, layout, set, count, writes);
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer cmd, VkPipelineLayout, VkShaderStageFlags,
                                              std::uint32_t offset, std::uint32_t size, const void *values) {
    Command &c = cmd->Add(Cmd::PushConstants);
    c.u[0] = offset;
    cmd->Attach(c, static_cast<const std::byte *>(values), size);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer cmd, std::uint32_t first, std::uint32_t count,
                                                  const VkBuffer *buffers, const VkDeviceSize *offsets) {
    Command &c = cmd->Add(Cmd::VertexBuffers);
    c.u[0] = first;
    std::vector<std::uint64_t> words;
    for (std::uint32_t i = 0; i < count; ++i) {
        words.push_back(reinterpret_cast<std::uintptr_t>(buffers[i]));
        words.push_back(offsets[i]);
    }
    cmd->Attach(c, words.data(), words.size());
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                                VkIndexType type) {
    Command &c = cmd->Add(Cmd::IndexBuffer);
    c.p[0] = buffer;
    c.d[0] = offset;
    c.u[0] = type;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer cmd, std::uint32_t, std::uint32_t,
                                            const VkViewport *viewport) {
    Command &c = cmd->Add(Cmd::Viewport);
    c.f[0] = viewport->x;
    c.f[1] = viewport->y;
    c.f[2] = viewport->width;
    c.f[3] = viewport->height;
    c.d[0] = static_cast<std::uint64_t>(viewport->minDepth * 1e6);
    c.d[1] = static_cast<std::uint64_t>(viewport->maxDepth * 1e6);
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer cmd, std::uint32_t, std::uint32_t, const VkRect2D *rect) {
    Command &c = cmd->Add(Cmd::Scissor);
    c.i = rect->offset.x;
    c.u[0] = static_cast<std::uint32_t>(rect->offset.y);
    c.u[1] = rect->extent.width;
    c.u[2] = rect->extent.height;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthBias(VkCommandBuffer cmd, float constant, float clamp, float slope) {
    Command &c = cmd->Add(Cmd::DepthBias);
    c.f[0] = constant;
    c.f[1] = clamp;
    c.f[2] = slope;
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilReference(VkCommandBuffer cmd, VkStencilFaceFlags, std::uint32_t value) {
    cmd->Add(Cmd::StencilReference).u[0] = value;
}
VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilCompareMask(VkCommandBuffer cmd, VkStencilFaceFlags, std::uint32_t value) {
    cmd->Add(Cmd::StencilCompareMask).u[0] = value;
}
VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilWriteMask(VkCommandBuffer cmd, VkStencilFaceFlags, std::uint32_t value) {
    cmd->Add(Cmd::StencilWriteMask).u[0] = value;
}
VKAPI_ATTR void VKAPI_CALL vkCmdSetBlendConstants(VkCommandBuffer cmd, const float constants[4]) {
    Command &c = cmd->Add(Cmd::BlendConstants);
    std::copy(constants, constants + 4, c.f);
}
VKAPI_ATTR void VKAPI_CALL vkCmdSetLineWidth(VkCommandBuffer, float) {}

VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer cmd, std::uint32_t vertices, std::uint32_t instances,
                                     std::uint32_t firstVertex, std::uint32_t firstInstance) {
    Command &c = cmd->Add(Cmd::Draw);
    c.u[0] = vertices;
    c.u[1] = instances;
    c.u[2] = firstVertex;
    c.u[3] = firstInstance;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(VkCommandBuffer cmd, std::uint32_t indices, std::uint32_t instances,
                                            std::uint32_t firstIndex, std::int32_t vertexOffset,
                                            std::uint32_t firstInstance) {
    Command &c = cmd->Add(Cmd::DrawIndexed);
    c.u[0] = indices;
    c.u[1] = instances;
    c.u[2] = firstIndex;
    c.i = vertexOffset;
    c.u[3] = firstInstance;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                             std::uint32_t count, std::uint32_t stride) {
    Command &c = cmd->Add(Cmd::DrawIndirect);
    c.p[0] = buffer;
    c.d[0] = offset;
    c.u[0] = count;
    c.u[1] = stride;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexedIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                                    std::uint32_t count, std::uint32_t stride) {
    Command &c = cmd->Add(Cmd::DrawIndexedIndirect);
    c.p[0] = buffer;
    c.d[0] = offset;
    c.u[0] = count;
    c.u[1] = stride;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize,
                                                  std::uint32_t, std::uint32_t) {
    std::fprintf(stderr, "vkweb: counted indirect draws are not available\n");
}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexedIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer,
                                                         VkDeviceSize, std::uint32_t, std::uint32_t) {
    std::fprintf(stderr, "vkweb: counted indirect draws are not available\n");
}

static Attachment ToAttachment(const VkRenderingAttachmentInfo &info) {
    Attachment out;
    out.view = info.imageView;
    out.resolve = info.resolveMode != VK_RESOLVE_MODE_NONE ? info.resolveImageView : nullptr;
    out.load = info.loadOp;
    out.store = info.storeOp;
    out.clear = info.clearValue;
    return out;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer cmd, const VkRenderingInfo *info) {
    Command &c = cmd->Add(Cmd::BeginRendering);
    Rendering rendering;
    rendering.area = info->renderArea;
    rendering.colorCount = std::min(info->colorAttachmentCount, 8u);
    for (std::uint32_t i = 0; i < rendering.colorCount; ++i) {
        rendering.colors[i] = ToAttachment(info->pColorAttachments[i]);
    }
    if (info->pDepthAttachment != nullptr) rendering.depth = ToAttachment(*info->pDepthAttachment);
    if (info->pStencilAttachment != nullptr) rendering.stencil = ToAttachment(*info->pStencilAttachment);
    cmd->Attach(c, &rendering, 1u);
}
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderingKHR(VkCommandBuffer cmd, const VkRenderingInfo *info) {
    vkCmdBeginRendering(cmd, info);
}
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer cmd) { cmd->Add(Cmd::EndRendering); }
VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderingKHR(VkCommandBuffer cmd) { cmd->Add(Cmd::EndRendering); }

VKAPI_ATTR void VKAPI_CALL vkCmdExecuteCommands(VkCommandBuffer cmd, std::uint32_t count,
                                                const VkCommandBuffer *buffers) {
    Command &c = cmd->Add(Cmd::Execute);
    std::vector<std::uint64_t> words;
    for (std::uint32_t i = 0; i < count; ++i) words.push_back(reinterpret_cast<std::uintptr_t>(buffers[i]));
    cmd->Attach(c, words.data(), words.size());
}

VKAPI_ATTR void VKAPI_CALL vkCmdClearAttachments(VkCommandBuffer cmd, std::uint32_t attachmentCount,
                                                 const VkClearAttachment *attachments, std::uint32_t rectCount,
                                                 const VkClearRect *rects) {
    for (std::uint32_t r = 0; r < rectCount; ++r) {
        for (std::uint32_t a = 0; a < attachmentCount; ++a) {
            Command &c = cmd->Add(Cmd::ClearAttachments);
            c.u[0] = attachments[a].aspectMask;
            c.u[1] = attachments[a].colorAttachment;
            c.i = rects[r].rect.offset.x;
            c.u[2] = static_cast<std::uint32_t>(rects[r].rect.offset.y);
            c.u[3] = rects[r].rect.extent.width;
            c.u[4] = rects[r].rect.extent.height;
            cmd->Attach(c, &attachments[a].clearValue, 1u);
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginQuery(VkCommandBuffer cmd, VkQueryPool pool, std::uint32_t query,
                                           VkQueryControlFlags) {
    Command &c = cmd->Add(Cmd::BeginQuery);
    c.p[0] = pool;
    c.u[0] = query;
}
VKAPI_ATTR void VKAPI_CALL vkCmdEndQuery(VkCommandBuffer cmd, VkQueryPool pool, std::uint32_t query) {
    Command &c = cmd->Add(Cmd::EndQuery);
    c.p[0] = pool;
    c.u[0] = query;
}
VKAPI_ATTR void VKAPI_CALL vkCmdResetQueryPool(VkCommandBuffer cmd, VkQueryPool pool, std::uint32_t first,
                                               std::uint32_t count) {
    Command &c = cmd->Add(Cmd::ResetQueries);
    c.p[0] = pool;
    c.u[0] = first;
    c.u[1] = count;
}
VKAPI_ATTR void VKAPI_CALL vkCmdWriteTimestamp(VkCommandBuffer cmd, VkPipelineStageFlagBits, VkQueryPool pool,
                                               std::uint32_t query) {
    Command &c = cmd->Add(Cmd::Timestamp);
    c.p[0] = pool;
    c.u[0] = query;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
                                                VkDependencyFlags, std::uint32_t, const VkMemoryBarrier *,
                                                std::uint32_t, const VkBufferMemoryBarrier *, std::uint32_t,
                                                const VkImageMemoryBarrier *) {
    // WebGPU orders and synchronises everything itself.
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo *) {}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer source, VkBuffer destination,
                                           std::uint32_t count, const VkBufferCopy *regions) {
    Command &c = cmd->Add(Cmd::CopyBuffer);
    c.p[0] = source;
    c.p[1] = destination;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer source, VkImage destination,
                                                  VkImageLayout, std::uint32_t count,
                                                  const VkBufferImageCopy *regions) {
    Command &c = cmd->Add(Cmd::CopyBufferToImage);
    c.p[0] = source;
    c.p[1] = destination;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cmd, VkImage source, VkImageLayout,
                                                  VkBuffer destination, std::uint32_t count,
                                                  const VkBufferImageCopy *regions) {
    Command &c = cmd->Add(Cmd::CopyImageToBuffer);
    c.p[0] = source;
    c.p[1] = destination;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer cmd, VkImage source, VkImageLayout, VkImage destination,
                                          VkImageLayout, std::uint32_t count, const VkImageCopy *regions) {
    Command &c = cmd->Add(Cmd::CopyImage);
    c.p[0] = source;
    c.p[1] = destination;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer cmd, VkImage source, VkImageLayout, VkImage destination,
                                          VkImageLayout, std::uint32_t count, const VkImageBlit *regions,
                                          VkFilter filter) {
    Command &c = cmd->Add(Cmd::Blit);
    c.p[0] = source;
    c.p[1] = destination;
    c.u[0] = filter;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdResolveImage(VkCommandBuffer cmd, VkImage source, VkImageLayout,
                                             VkImage destination, VkImageLayout, std::uint32_t count,
                                             const VkImageResolve *regions) {
    Command &c = cmd->Add(Cmd::Resolve);
    c.p[0] = source;
    c.p[1] = destination;
    cmd->Attach(c, regions, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdFillBuffer(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                           VkDeviceSize size, std::uint32_t value) {
    Command &c = cmd->Add(Cmd::FillBuffer);
    c.p[0] = buffer;
    c.d[0] = offset;
    c.d[1] = size == VK_WHOLE_SIZE ? buffer->size - offset : size;
    c.u[0] = value;
}

VKAPI_ATTR void VKAPI_CALL vkCmdUpdateBuffer(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                             VkDeviceSize size, const void *data) {
    Command &c = cmd->Add(Cmd::UpdateBuffer);
    c.p[0] = buffer;
    c.d[0] = offset;
    cmd->Attach(c, static_cast<const std::byte *>(data), static_cast<std::size_t>(size));
}

VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer cmd, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    Command &c = cmd->Add(Cmd::Dispatch);
    c.u[0] = x;
    c.u[1] = y;
    c.u[2] = z;
}

VKAPI_ATTR void VKAPI_CALL vkCmdDispatchIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset) {
    Command &c = cmd->Add(Cmd::DispatchIndirect);
    c.p[0] = buffer;
    c.d[0] = offset;
}

}  // extern "C"

#define _GNU_SOURCE
#include <vulkan/vk_layer.h>

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define FV_QUERY_TRACE_MAGIC 0x51564c46u
#define FV_QUERY_TRACE_VERSION 1u
#define FV_QUERY_TRACE_CAPACITY 2000000u
#define FV_POOL_CAPACITY 128u
#define FV_COMMAND_CAPACITY 256u

enum FvQueryEventKind {
    FV_QUERY_CREATE = 1,
    FV_QUERY_DESTROY = 2,
    FV_QUERY_RESET = 3,
    FV_QUERY_BEGIN = 4,
    FV_QUERY_DRAW = 5,
    FV_QUERY_END = 6,
    FV_QUERY_RESULT = 7,
    FV_COMMAND_BEGIN = 8,
    FV_QUEUE_SUBMIT = 9,
};

struct FvQueryEvent {
    uint64_t sequence;
    uint64_t pool;
    uint64_t command_buffer;
    uint64_t value;
    uint32_t kind;
    uint32_t query;
    uint32_t count;
    uint32_t flags;
    int32_t result;
    uint32_t data_size;
    uint64_t stride;
};

struct FvQueryTrace {
    uint32_t magic;
    uint32_t version;
    uint32_t capacity;
    uint32_t count;
    uint32_t overflow;
    uint32_t reserved[3];
    struct FvQueryEvent events[FV_QUERY_TRACE_CAPACITY];
};

_Static_assert(sizeof(struct FvQueryEvent) == 64u,
               "Vulkan query event ABI changed");
_Static_assert(offsetof(struct FvQueryTrace, events) == 32u,
               "Vulkan query trace header ABI changed");

struct FvPoolState {
    VkQueryPool pool;
    VkQueryType type;
};

struct FvCommandState {
    VkCommandBuffer command_buffer;
    VkQueryPool pool;
    uint32_t query;
    VkQueryControlFlags flags;
};

static PFN_vkGetInstanceProcAddr fv_next_gipa;
static PFN_vkGetDeviceProcAddr fv_next_gdpa;
static PFN_vkCreateQueryPool fv_next_create_query_pool;
static PFN_vkDestroyQueryPool fv_next_destroy_query_pool;
static PFN_vkResetQueryPool fv_next_reset_query_pool;
static PFN_vkCmdResetQueryPool fv_next_cmd_reset_query_pool;
static PFN_vkCmdBeginQuery fv_next_cmd_begin_query;
static PFN_vkCmdDraw fv_next_cmd_draw;
static PFN_vkCmdEndQuery fv_next_cmd_end_query;
static PFN_vkGetQueryPoolResults fv_next_get_query_pool_results;
static PFN_vkBeginCommandBuffer fv_next_begin_command_buffer;
static PFN_vkQueueSubmit fv_next_queue_submit;
static PFN_vkQueueSubmit2 fv_next_queue_submit2;
static struct FvQueryTrace *fv_trace;
static struct FvPoolState fv_pools[FV_POOL_CAPACITY];
static struct FvCommandState fv_commands[FV_COMMAND_CAPACITY];

static uint64_t FvHandle(const void *handle) {
    return (uint64_t)(uintptr_t)handle;
}

static void FvOpenTrace(void) {
    if (fv_trace != NULL)
        return;
    const char *path = getenv("FV_VULKAN_QUERY_TRACE_PATH");
    if (path == NULL || path[0] == '\0')
        return;
    const size_t size = sizeof(struct FvQueryTrace);
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return;
    }
    void *mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (mapping == MAP_FAILED)
        return;
    fv_trace = mapping;
    memset(fv_trace, 0, 32u);
    fv_trace->magic = FV_QUERY_TRACE_MAGIC;
    fv_trace->version = FV_QUERY_TRACE_VERSION;
    fv_trace->capacity = FV_QUERY_TRACE_CAPACITY;
}

static void FvRecord(uint32_t kind, VkQueryPool pool,
                     VkCommandBuffer command_buffer, uint32_t query,
                     uint32_t count, uint32_t flags, VkResult result,
                     uint32_t data_size, uint64_t stride, uint64_t value) {
    if (fv_trace == NULL)
        return;
    uint32_t index = __atomic_fetch_add(&fv_trace->count, 1u, __ATOMIC_RELAXED);
    if (index >= fv_trace->capacity) {
        __atomic_store_n(&fv_trace->overflow, 1u, __ATOMIC_RELAXED);
        return;
    }
    struct FvQueryEvent *event = &fv_trace->events[index];
    event->sequence = (uint64_t)index + 1u;
    event->pool = (uint64_t)pool;
    event->command_buffer = FvHandle(command_buffer);
    event->value = value;
    event->kind = kind;
    event->query = query;
    event->count = count;
    event->flags = flags;
    event->result = result;
    event->data_size = data_size;
    event->stride = stride;
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static void FvRememberPool(VkQueryPool pool, VkQueryType type) {
    for (uint32_t i = 0; i < FV_POOL_CAPACITY; ++i) {
        if (fv_pools[i].pool == VK_NULL_HANDLE || fv_pools[i].pool == pool) {
            fv_pools[i].type = type;
            __atomic_store_n(&fv_pools[i].pool, pool, __ATOMIC_RELEASE);
            return;
        }
    }
}

static VkQueryType FvPoolType(VkQueryPool pool) {
    for (uint32_t i = 0; i < FV_POOL_CAPACITY; ++i) {
        if (__atomic_load_n(&fv_pools[i].pool, __ATOMIC_ACQUIRE) == pool)
            return fv_pools[i].type;
    }
    return VK_QUERY_TYPE_MAX_ENUM;
}

static void FvForgetPool(VkQueryPool pool) {
    for (uint32_t i = 0; i < FV_POOL_CAPACITY; ++i) {
        if (__atomic_load_n(&fv_pools[i].pool, __ATOMIC_ACQUIRE) == pool) {
            __atomic_store_n(
                &fv_pools[i].pool, VK_NULL_HANDLE, __ATOMIC_RELEASE);
            return;
        }
    }
}

static struct FvCommandState *FvCommand(VkCommandBuffer command_buffer) {
    for (uint32_t i = 0; i < FV_COMMAND_CAPACITY; ++i) {
        if (fv_commands[i].command_buffer == command_buffer)
            return &fv_commands[i];
        if (fv_commands[i].command_buffer == VK_NULL_HANDLE) {
            fv_commands[i].command_buffer = command_buffer;
            return &fv_commands[i];
        }
    }
    return NULL;
}

VKAPI_ATTR VkResult VKAPI_CALL FvCreateQueryPool(
        VkDevice device, const VkQueryPoolCreateInfo *create_info,
        const VkAllocationCallbacks *allocator, VkQueryPool *pool) {
    VkResult result = fv_next_create_query_pool(
        device, create_info, allocator, pool);
    if (result == VK_SUCCESS) {
        FvRememberPool(*pool, create_info->queryType);
        if (create_info->queryType == VK_QUERY_TYPE_OCCLUSION)
            FvRecord(FV_QUERY_CREATE, *pool, VK_NULL_HANDLE, 0u,
                     create_info->queryCount, create_info->flags, result,
                     0u, 0u, 0u);
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL FvDestroyQueryPool(
        VkDevice device, VkQueryPool pool,
        const VkAllocationCallbacks *allocator) {
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION)
        FvRecord(FV_QUERY_DESTROY, pool, VK_NULL_HANDLE, 0u, 0u, 0u,
                 VK_SUCCESS, 0u, 0u, 0u);
    FvForgetPool(pool);
    fv_next_destroy_query_pool(device, pool, allocator);
}

VKAPI_ATTR void VKAPI_CALL FvResetQueryPool(
        VkDevice device, VkQueryPool pool, uint32_t first_query,
        uint32_t query_count) {
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION)
        FvRecord(FV_QUERY_RESET, pool, VK_NULL_HANDLE, first_query,
                 query_count, 0u, VK_SUCCESS, 0u, 0u, 0u);
    fv_next_reset_query_pool(device, pool, first_query, query_count);
}

VKAPI_ATTR void VKAPI_CALL FvCmdResetQueryPool(
        VkCommandBuffer command_buffer, VkQueryPool pool,
        uint32_t first_query, uint32_t query_count) {
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION)
        FvRecord(FV_QUERY_RESET, pool, command_buffer, first_query,
                 query_count, 0u, VK_SUCCESS, 0u, 0u, 0u);
    fv_next_cmd_reset_query_pool(
        command_buffer, pool, first_query, query_count);
}

VKAPI_ATTR void VKAPI_CALL FvCmdBeginQuery(
        VkCommandBuffer command_buffer, VkQueryPool pool, uint32_t query,
        VkQueryControlFlags flags) {
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION) {
        struct FvCommandState *state = FvCommand(command_buffer);
        if (state != NULL) {
            state->pool = pool;
            state->query = query;
            state->flags = flags;
        }
        FvRecord(FV_QUERY_BEGIN, pool, command_buffer, query, 1u, flags,
                 VK_SUCCESS, 0u, 0u, 0u);
    }
    fv_next_cmd_begin_query(command_buffer, pool, query, flags);
}

VKAPI_ATTR void VKAPI_CALL FvCmdDraw(
        VkCommandBuffer command_buffer, uint32_t vertex_count,
        uint32_t instance_count, uint32_t first_vertex,
        uint32_t first_instance) {
    struct FvCommandState *state = FvCommand(command_buffer);
    if (state != NULL && state->pool != VK_NULL_HANDLE) {
        uint64_t value = ((uint64_t)first_vertex << 32u) | first_instance;
        FvRecord(FV_QUERY_DRAW, state->pool, command_buffer, state->query,
                 vertex_count, state->flags, VK_SUCCESS, instance_count,
                 0u, value);
    }
    fv_next_cmd_draw(command_buffer, vertex_count, instance_count,
                     first_vertex, first_instance);
}

VKAPI_ATTR void VKAPI_CALL FvCmdEndQuery(
        VkCommandBuffer command_buffer, VkQueryPool pool, uint32_t query) {
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION) {
        FvRecord(FV_QUERY_END, pool, command_buffer, query, 1u, 0u,
                 VK_SUCCESS, 0u, 0u, 0u);
        struct FvCommandState *state = FvCommand(command_buffer);
        if (state != NULL && state->pool == pool && state->query == query)
            state->pool = VK_NULL_HANDLE;
    }
    fv_next_cmd_end_query(command_buffer, pool, query);
}

VKAPI_ATTR VkResult VKAPI_CALL FvGetQueryPoolResults(
        VkDevice device, VkQueryPool pool, uint32_t first_query,
        uint32_t query_count, size_t data_size, void *data,
        VkDeviceSize stride, VkQueryResultFlags flags) {
    VkResult result = fv_next_get_query_pool_results(
        device, pool, first_query, query_count, data_size, data, stride, flags);
    if (FvPoolType(pool) == VK_QUERY_TYPE_OCCLUSION) {
        uint64_t value = 0u;
        if (result == VK_SUCCESS && data != NULL) {
            if ((flags & VK_QUERY_RESULT_64_BIT) &&
                    data_size >= sizeof(value))
                memcpy(&value, data, sizeof(value));
            else if (!(flags & VK_QUERY_RESULT_64_BIT) &&
                    data_size >= sizeof(uint32_t)) {
                uint32_t value32 = 0u;
                memcpy(&value32, data, sizeof(value32));
                value = value32;
            }
        }
        FvRecord(FV_QUERY_RESULT, pool, VK_NULL_HANDLE, first_query,
                 query_count, flags, result, (uint32_t)data_size,
                 (uint64_t)stride, value);
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL FvBeginCommandBuffer(
        VkCommandBuffer command_buffer,
        const VkCommandBufferBeginInfo *begin_info) {
    VkResult result = fv_next_begin_command_buffer(command_buffer, begin_info);
    if (result == VK_SUCCESS)
        FvRecord(FV_COMMAND_BEGIN, VK_NULL_HANDLE, command_buffer, 0u, 0u,
                 begin_info->flags, result, 0u, 0u, 0u);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL FvQueueSubmit(
        VkQueue queue, uint32_t submit_count, const VkSubmitInfo *submits,
        VkFence fence) {
    VkResult result = fv_next_queue_submit(queue, submit_count, submits, fence);
    if (result == VK_SUCCESS) {
        for (uint32_t i = 0; i < submit_count; ++i) {
            for (uint32_t j = 0; j < submits[i].commandBufferCount; ++j) {
                FvRecord(FV_QUEUE_SUBMIT,
                         (VkQueryPool)(uintptr_t)queue,
                         submits[i].pCommandBuffers[j], i, submit_count, j,
                         result, submits[i].commandBufferCount, 0u,
                         (uint64_t)fence);
            }
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL FvQueueSubmit2(
        VkQueue queue, uint32_t submit_count, const VkSubmitInfo2 *submits,
        VkFence fence) {
    VkResult result = fv_next_queue_submit2(
        queue, submit_count, submits, fence);
    if (result == VK_SUCCESS) {
        for (uint32_t i = 0; i < submit_count; ++i) {
            for (uint32_t j = 0; j < submits[i].commandBufferInfoCount; ++j) {
                FvRecord(FV_QUEUE_SUBMIT,
                         (VkQueryPool)(uintptr_t)queue,
                         submits[i].pCommandBufferInfos[j].commandBuffer,
                         i, submit_count, j, result,
                         submits[i].commandBufferInfoCount, 0u,
                         (uint64_t)fence);
            }
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL FvCreateInstance(
        const VkInstanceCreateInfo *create_info,
        const VkAllocationCallbacks *allocator, VkInstance *instance) {
    VkLayerInstanceCreateInfo *chain =
        (VkLayerInstanceCreateInfo *)create_info->pNext;
    while (chain != NULL &&
           (chain->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO ||
            chain->function != VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo *)chain->pNext;
    if (chain == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr next_gipa =
        chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkCreateInstance next_create_instance =
        (PFN_vkCreateInstance)next_gipa(VK_NULL_HANDLE, "vkCreateInstance");
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    VkResult result = next_create_instance(create_info, allocator, instance);
    if (result == VK_SUCCESS)
        fv_next_gipa = next_gipa;
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL FvCreateDevice(
        VkPhysicalDevice physical_device,
        const VkDeviceCreateInfo *create_info,
        const VkAllocationCallbacks *allocator, VkDevice *device) {
    VkLayerDeviceCreateInfo *chain =
        (VkLayerDeviceCreateInfo *)create_info->pNext;
    while (chain != NULL &&
           (chain->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO ||
            chain->function != VK_LAYER_LINK_INFO))
        chain = (VkLayerDeviceCreateInfo *)chain->pNext;
    if (chain == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr next_gipa =
        chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_gdpa =
        chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    PFN_vkCreateDevice next_create_device =
        (PFN_vkCreateDevice)next_gipa(VK_NULL_HANDLE, "vkCreateDevice");
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    VkResult result = next_create_device(
        physical_device, create_info, allocator, device);
    if (result != VK_SUCCESS)
        return result;
    fv_next_gdpa = next_gdpa;
    fv_next_create_query_pool = (PFN_vkCreateQueryPool)
        next_gdpa(*device, "vkCreateQueryPool");
    fv_next_destroy_query_pool = (PFN_vkDestroyQueryPool)
        next_gdpa(*device, "vkDestroyQueryPool");
    fv_next_reset_query_pool = (PFN_vkResetQueryPool)
        next_gdpa(*device, "vkResetQueryPool");
    fv_next_cmd_reset_query_pool = (PFN_vkCmdResetQueryPool)
        next_gdpa(*device, "vkCmdResetQueryPool");
    fv_next_cmd_begin_query = (PFN_vkCmdBeginQuery)
        next_gdpa(*device, "vkCmdBeginQuery");
    fv_next_cmd_draw = (PFN_vkCmdDraw)next_gdpa(*device, "vkCmdDraw");
    fv_next_cmd_end_query = (PFN_vkCmdEndQuery)
        next_gdpa(*device, "vkCmdEndQuery");
    fv_next_get_query_pool_results = (PFN_vkGetQueryPoolResults)
        next_gdpa(*device, "vkGetQueryPoolResults");
    fv_next_begin_command_buffer = (PFN_vkBeginCommandBuffer)
        next_gdpa(*device, "vkBeginCommandBuffer");
    fv_next_queue_submit = (PFN_vkQueueSubmit)
        next_gdpa(*device, "vkQueueSubmit");
    fv_next_queue_submit2 = (PFN_vkQueueSubmit2)
        next_gdpa(*device, "vkQueueSubmit2");
    if (fv_next_queue_submit2 == NULL)
        fv_next_queue_submit2 = (PFN_vkQueueSubmit2)
            next_gdpa(*device, "vkQueueSubmit2KHR");
    FvOpenTrace();
    return result;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FvGetDeviceProcAddr(
        VkDevice device, const char *name) {
    if (strcmp(name, "vkGetDeviceProcAddr") == 0)
        return (PFN_vkVoidFunction)FvGetDeviceProcAddr;
    if (strcmp(name, "vkCreateQueryPool") == 0)
        return (PFN_vkVoidFunction)FvCreateQueryPool;
    if (strcmp(name, "vkDestroyQueryPool") == 0)
        return (PFN_vkVoidFunction)FvDestroyQueryPool;
    if (strcmp(name, "vkResetQueryPool") == 0)
        return (PFN_vkVoidFunction)FvResetQueryPool;
    if (strcmp(name, "vkCmdResetQueryPool") == 0)
        return (PFN_vkVoidFunction)FvCmdResetQueryPool;
    if (strcmp(name, "vkCmdBeginQuery") == 0)
        return (PFN_vkVoidFunction)FvCmdBeginQuery;
    if (strcmp(name, "vkCmdDraw") == 0)
        return (PFN_vkVoidFunction)FvCmdDraw;
    if (strcmp(name, "vkCmdEndQuery") == 0)
        return (PFN_vkVoidFunction)FvCmdEndQuery;
    if (strcmp(name, "vkGetQueryPoolResults") == 0)
        return (PFN_vkVoidFunction)FvGetQueryPoolResults;
    if (strcmp(name, "vkBeginCommandBuffer") == 0)
        return (PFN_vkVoidFunction)FvBeginCommandBuffer;
    if (strcmp(name, "vkQueueSubmit") == 0)
        return (PFN_vkVoidFunction)FvQueueSubmit;
    if ((strcmp(name, "vkQueueSubmit2") == 0 ||
         strcmp(name, "vkQueueSubmit2KHR") == 0) &&
            fv_next_queue_submit2 != NULL)
        return (PFN_vkVoidFunction)FvQueueSubmit2;
    return fv_next_gdpa != NULL ? fv_next_gdpa(device, name) : NULL;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FvGetInstanceProcAddr(
        VkInstance instance, const char *name) {
    if (strcmp(name, "vkGetInstanceProcAddr") == 0)
        return (PFN_vkVoidFunction)FvGetInstanceProcAddr;
    if (strcmp(name, "vkGetDeviceProcAddr") == 0)
        return (PFN_vkVoidFunction)FvGetDeviceProcAddr;
    if (strcmp(name, "vkCreateInstance") == 0)
        return (PFN_vkVoidFunction)FvCreateInstance;
    if (strcmp(name, "vkCreateDevice") == 0)
        return (PFN_vkVoidFunction)FvCreateDevice;
    return fv_next_gipa != NULL ? fv_next_gipa(instance, name) : NULL;
}

VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(
        VkNegotiateLayerInterface *version) {
    if (version == NULL || version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (version->loaderLayerInterfaceVersion > 2u)
        version->loaderLayerInterfaceVersion = 2u;
    version->pfnGetInstanceProcAddr = FvGetInstanceProcAddr;
    version->pfnGetDeviceProcAddr = FvGetDeviceProcAddr;
    version->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}

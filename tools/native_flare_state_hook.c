#include <windows.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;

#define FV_FLARE_CAPTURE_MAGIC 0x4c465646u
#define FV_FLARE_CAPTURE_CAPACITY 200000u
#define FV_FLARE_QUERY_CAPTURE_CAPACITY 400000u
#define FV_RACE2_OFFSET_CAPTURE_CAPACITY 10000u
#define FV_DXVK_QUERY_SNAPSHOT_CAPACITY 512u
#define FV_FLARE_FLUSH_EVENT "ForeverViewerFlareStateFlush"

typedef struct {
    u32 record;
    u32 source;
    u32 race_time_ms;
    u32 frame_delta_bits;
    u32 previous_intensity_bits;
    u32 visible_intensity_bits;
    u32 frame_index;
    u32 sequence;
    u32 query_initialized;
    u32 query_samples;
    u32 query_generation;
    u32 query_slot_indices[4];
    u32 query_slot_generations[4];
    u32 query_issue_index;
    u32 query_read_index;
    u32 query_pending_count;
} FvFlareState;

typedef struct {
    u32 record;
    u32 source;
    u32 race_time_ms;
    u32 words[6];
    u32 frame_index;
    u32 sequence;
} FvFlareSubmit;

typedef struct {
    u32 race_time_ms;
    u32 primitive_type;
    u32 start_vertex;
    u32 primitive_count;
    u32 return_address;
    u32 parent_return_address;
    u32 frame_index;
    u32 sequence;
    u32 active_query;
    u32 world_transform_result;
    u32 world_transform[16];
} FvFlareDraw;

typedef struct {
    u32 race_time_ms;
    u32 renderer;
    u32 output;
    u32 return_address;
    u32 words[5];
    u32 prepared_color;
    u32 frame_index;
    u32 sequence;
} FvFlareQuad;

typedef struct {
    u32 query;
    u32 race_time_ms;
    u32 kind;
    u32 query_type;
    u32 argument;
    u32 data_size;
    u32 result;
    u32 data_value;
    u32 return_address;
    u32 frame_index;
    u32 sequence;
} FvFlareQuery;

typedef struct {
    u32 race_time_ms;
    u32 offset_x_bits;
    u32 offset_z_bits;
    u32 length_squared_bits;
    u32 tracking_bits[9];
    u32 distance_bits;
    u32 gas_value_bits;
    u32 gas_direction;
    u32 distance_velocity_bits;
    u32 camera_time_ms;
    u32 gas_transition_start_ms;
    u32 controller_pointer;
    u32 target_id;
    u32 cached_target_id;
    u32 gas_transition_flag;
    u32 gas_active;
    u32 gas_pre_value_bits;
    u32 gas_pre_transition_start_ms;
    u32 gas_pre_direction;
    u32 gas_pre_transition_flag;
    u32 entry_target_id;
    u32 entry_cached_target_id;
    u32 entry_gas_transition_start_ms;
    u32 entry_gas_direction;
    u32 entry_gas_transition_flag;
    u32 entry_return_address;
    u32 controller_vtable;
    u32 reset_method;
    u32 last_reset_race_time_ms;
    u32 last_reset_return_address;
    u32 reset_count;
    u32 frame_index;
    u32 sequence;
} FvRace2Offset;

typedef struct {
    u32 query;
    u32 race_time_ms;
    u32 frame_index;
    u32 sequence;
    u32 dxvk_query;
    u32 status;
    u32 vector_capacity;
    u32 vector_size;
    u32 gpu_readable_mask;
    u32 renderdoc_wrapper_readable_mask;
    u32 d3d_query_words[16];
    u32 dxvk_query_words[40];
    u32 gpu_query_pointers[8];
    u32 gpu_query_words[8][6];
    u32 renderdoc_wrapper_words[8][5];
    u32 post_dxvk_query_words[40];
    u32 post_status;
    u32 post_reserved;
} FvDxvkQuerySnapshot;

_Static_assert(sizeof(FvDxvkQuerySnapshot) == 816u,
               "DXVK query snapshot ABI changed");

typedef HRESULT (WINAPI *FvDrawPrimitive)(
    void *device, u32 primitive_type, u32 start_vertex, u32 primitive_count);
typedef HRESULT (WINAPI *FvPresent)(
    void *device, const RECT *source, const RECT *destination,
    HWND destination_window, const RGNDATA *dirty_region);
typedef HRESULT (WINAPI *FvCreateQuery)(
    void *device, u32 query_type, void **query);
typedef HRESULT (WINAPI *FvGetTransform)(
    void *device, u32 state, void *matrix);
typedef u32 (WINAPI *FvQueryGetType)(void *query);
typedef HRESULT (WINAPI *FvQueryIssue)(void *query, u32 flags);
typedef HRESULT (WINAPI *FvQueryGetData)(
    void *query, void *data, u32 size, u32 flags);

static HMODULE g_executable;
void *g_flare_return __attribute__((used));
void *g_draw_return __attribute__((used));
void *g_quad_return __attribute__((used));
void *g_race2_entry_return __attribute__((used));
void *g_race2_gas_input_return __attribute__((used));
void *g_race2_offset_return __attribute__((used));
void *g_race2_reset_return __attribute__((used));
static HANDLE g_flush_event;
static char g_capture_path[MAX_PATH];
static volatile LONG g_capture_enabled = 1;
static volatile LONG g_writers;
static volatile LONG g_frame_index;
static volatile LONG g_sequence;
static volatile LONG g_count;
static volatile LONG g_dropped;
static FvFlareState g_states[FV_FLARE_CAPTURE_CAPACITY];
static volatile LONG g_submit_count;
static volatile LONG g_submit_dropped;
static FvFlareSubmit g_submissions[FV_FLARE_CAPTURE_CAPACITY];
static volatile LONG g_draw_count;
static volatile LONG g_draw_dropped;
static FvFlareDraw g_draws[FV_FLARE_CAPTURE_CAPACITY];
static volatile LONG g_draw_install_status = 4;
static FvDrawPrimitive g_draw_primitive;
static FvPresent g_present;
static FvCreateQuery g_create_query;
static FvGetTransform g_get_transform;
static volatile LONG g_quad_count;
static volatile LONG g_quad_dropped;
static FvFlareQuad g_quads[FV_FLARE_CAPTURE_CAPACITY];
static volatile LONG g_quad_install_status = 4;
static volatile LONG g_query_install_status = 4;
static FvQueryGetType g_query_get_type;
static FvQueryIssue g_query_issue;
static FvQueryGetData g_query_get_data;
static void *volatile g_active_occlusion_query;
static volatile LONG g_query_count;
static volatile LONG g_query_dropped;
static FvFlareQuery g_queries[FV_FLARE_QUERY_CAPTURE_CAPACITY];
static volatile LONG g_race2_offset_install_status = 4;
static volatile LONG g_race2_offset_count;
static volatile LONG g_race2_offset_dropped;
static FvRace2Offset g_race2_offsets[FV_RACE2_OFFSET_CAPTURE_CAPACITY];
static volatile LONG g_dxvk_query_snapshot_count;
static volatile LONG g_dxvk_query_snapshot_dropped;
static FvDxvkQuerySnapshot
    g_dxvk_query_snapshots[FV_DXVK_QUERY_SNAPSHOT_CAPACITY];
static const void *g_race2_gas_controller;
static u32 g_race2_gas_time_ms;
static u32 g_race2_gas_active;
static u32 g_race2_gas_pre_value_bits;
static u32 g_race2_gas_pre_transition_start_ms;
static u32 g_race2_gas_pre_direction;
static u32 g_race2_gas_pre_transition_flag;
static const void *g_race2_entry_controller;
static u32 g_race2_entry_target_id;
static u32 g_race2_entry_cached_target_id;
static u32 g_race2_entry_gas_transition_start_ms;
static u32 g_race2_entry_gas_direction;
static u32 g_race2_entry_gas_transition_flag;
static u32 g_race2_entry_return_address;
static u32 g_race2_entry_controller_vtable;
static u32 g_race2_entry_reset_method;
static u32 g_race2_gas_entry_target_id;
static u32 g_race2_gas_entry_cached_target_id;
static u32 g_race2_gas_entry_transition_start_ms;
static u32 g_race2_gas_entry_direction;
static u32 g_race2_gas_entry_transition_flag;
static u32 g_race2_gas_entry_return_address;
static u32 g_race2_gas_entry_controller_vtable;
static u32 g_race2_gas_entry_reset_method;
static const void *g_race2_reset_controller;
static u32 g_race2_reset_race_time_ms;
static u32 g_race2_reset_return_address;
static volatile LONG g_race2_reset_count;
static u32 g_race2_gas_last_reset_race_time_ms;
static u32 g_race2_gas_last_reset_return_address;
static u32 g_race2_gas_reset_count;
static u32 g_trace_end_ms = 2500u;
static u32 g_trace_begin_ms;

static int trace_clock_in_range(u32 clock) {
    return clock >= g_trace_begin_ms && clock <= g_trace_end_ms;
}

static u32 read_u32(const void *base, uintptr_t offset) {
    return *(const u32 *)((const u8 *)base + offset);
}

static void *read_ptr(const void *base, uintptr_t offset) {
    return *(void *const *)((const u8 *)base + offset);
}

static u32 read_race_time(void) {
    void *timer_owner = *(void **)0x00d731e0;
    void *timer = timer_owner == NULL ? NULL : read_ptr(timer_owner, 0x14);
    if (timer == NULL && timer_owner != NULL)
        timer = (u8 *)timer_owner + 0xa0;
    return timer == NULL ? UINT32_MAX : read_u32(timer, 0x14);
}

static void stamp_event(u32 *frame_index, u32 *sequence) {
    *frame_index = (u32)InterlockedCompareExchange(&g_frame_index, 0, 0);
    *sequence = (u32)(InterlockedIncrement(&g_sequence) - 1);
}

enum {
    FV_FLARE_QUERY_CREATE = 0,
    FV_FLARE_QUERY_ISSUE = 1,
    FV_FLARE_QUERY_GET_DATA = 2,
    FV_D3DQUERYTYPE_OCCLUSION = 9,
    FV_DXVK_SNAPSHOT_D3D_READABLE = 1u << 0,
    FV_DXVK_SNAPSHOT_POINTER_PRESENT = 1u << 1,
    FV_DXVK_SNAPSHOT_QUERY_READABLE = 1u << 2,
    FV_DXVK_SNAPSHOT_VECTOR_VALID = 1u << 3,
    FV_DXVK_SNAPSHOT_STORAGE_READABLE = 1u << 4,
    FV_DXVK_SNAPSHOT_VECTOR_TRUNCATED = 1u << 5,
};

static int readable_range(const void *pointer, size_t size) {
    uintptr_t cursor = (uintptr_t)pointer;
    const uintptr_t end = cursor + size;
    if (pointer == NULL || end < cursor)
        return 0;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory;
        if (VirtualQuery((const void *)cursor, &memory, sizeof(memory)) == 0 ||
                memory.State != MEM_COMMIT ||
                (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
            return 0;
        const uintptr_t region_end =
            (uintptr_t)memory.BaseAddress + memory.RegionSize;
        if (region_end <= cursor)
            return 0;
        cursor = region_end < end ? region_end : end;
    }
    return 1;
}

static int copy_process_memory(void *destination, const void *source,
                               size_t size) {
    SIZE_T copied = 0;
    return source != NULL && ReadProcessMemory(
        GetCurrentProcess(), source, destination, size, &copied) &&
        copied == size;
}

static void snapshot_dxvk_query(
        void *query, u32 race_time_ms, FvDxvkQuerySnapshot *snapshot) {
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->query = (u32)(uintptr_t)query;
    snapshot->race_time_ms = race_time_ms;
    if (!readable_range(query, sizeof(snapshot->d3d_query_words)))
        return;
    memcpy(snapshot->d3d_query_words, query,
           sizeof(snapshot->d3d_query_words));
    snapshot->status |= FV_DXVK_SNAPSHOT_D3D_READABLE;
    void *dxvk_query = (void *)(uintptr_t)snapshot->d3d_query_words[6];
    snapshot->dxvk_query = (u32)(uintptr_t)dxvk_query;
    if (dxvk_query == NULL)
        return;
    snapshot->status |= FV_DXVK_SNAPSHOT_POINTER_PRESENT;
    if (!readable_range(dxvk_query, sizeof(snapshot->dxvk_query_words)))
        return;
    memcpy(snapshot->dxvk_query_words, dxvk_query,
           sizeof(snapshot->dxvk_query_words));
    snapshot->status |= FV_DXVK_SNAPSHOT_QUERY_READABLE;
    snapshot->vector_capacity = snapshot->dxvk_query_words[30];
    snapshot->vector_size = snapshot->dxvk_query_words[31];
    if (snapshot->vector_size > snapshot->vector_capacity)
        return;
    snapshot->status |= FV_DXVK_SNAPSHOT_VECTOR_VALID;
    if (snapshot->vector_size > 8) {
        snapshot->status |= FV_DXVK_SNAPSHOT_VECTOR_TRUNCATED;
        return;
    }
    const void *storage = &snapshot->dxvk_query_words[32];
    if (snapshot->vector_capacity > 8)
        storage = (const void *)(uintptr_t)snapshot->dxvk_query_words[32];
    const size_t storage_size =
        snapshot->vector_size * sizeof(snapshot->gpu_query_pointers[0]);
    if (storage_size != 0 && !readable_range(storage, storage_size))
        return;
    if (storage_size != 0)
        memcpy(snapshot->gpu_query_pointers, storage, storage_size);
    snapshot->status |= FV_DXVK_SNAPSHOT_STORAGE_READABLE;
    for (u32 index = 0; index < snapshot->vector_size; ++index) {
        const void *gpu_query = (const void *)(uintptr_t)
            snapshot->gpu_query_pointers[index];
        if (!readable_range(gpu_query, sizeof(snapshot->gpu_query_words[index])))
            continue;
        memcpy(snapshot->gpu_query_words[index], gpu_query,
               sizeof(snapshot->gpu_query_words[index]));
        snapshot->gpu_readable_mask |= 1u << index;
        const u32 *gpu_words = snapshot->gpu_query_words[index];
        const void *wrapper = (const void *)(uintptr_t)gpu_words[2];
        if ((gpu_words[3] == 0 || gpu_words[3] == UINT32_MAX) &&
                copy_process_memory(
                snapshot->renderdoc_wrapper_words[index], wrapper,
                sizeof(snapshot->renderdoc_wrapper_words[index]))) {
            snapshot->renderdoc_wrapper_readable_mask |= 1u << index;
        }
    }
}

static void snapshot_dxvk_query_after(FvDxvkQuerySnapshot *snapshot) {
    const void *dxvk_query = (const void *)(uintptr_t)snapshot->dxvk_query;
    if (copy_process_memory(snapshot->post_dxvk_query_words, dxvk_query,
                            sizeof(snapshot->post_dxvk_query_words)))
        snapshot->post_status = 1u;
}

static u32 log_query(
        void *query, u32 kind, u32 query_type, u32 argument, u32 data_size,
        HRESULT result, u32 data_value, u32 return_address) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return UINT32_MAX;
    InterlockedIncrement(&g_writers);
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0) {
        InterlockedDecrement(&g_writers);
        return UINT32_MAX;
    }
    u32 sequence = UINT32_MAX;
    const u32 race_time_ms = read_race_time();
    if (kind == FV_FLARE_QUERY_CREATE || trace_clock_in_range(race_time_ms)) {
        const LONG index = InterlockedIncrement(&g_query_count) - 1;
        if ((u32)index >= FV_FLARE_QUERY_CAPTURE_CAPACITY) {
            InterlockedIncrement(&g_query_dropped);
        } else {
            FvFlareQuery *event = &g_queries[index];
            event->query = (u32)(uintptr_t)query;
            event->race_time_ms = race_time_ms;
            event->kind = kind;
            event->query_type = query_type;
            event->argument = argument;
            event->data_size = data_size;
            event->result = (u32)result;
            event->data_value = data_value;
            event->return_address = return_address;
            stamp_event(&event->frame_index, &event->sequence);
            sequence = event->sequence;
        }
    }
    InterlockedDecrement(&g_writers);
    return sequence;
}

static HRESULT WINAPI FvQueryIssueHook(void *query, u32 flags) {
    const u32 query_type = g_query_get_type(query);
    const HRESULT result = g_query_issue(query, flags);
    if (query_type == FV_D3DQUERYTYPE_OCCLUSION) {
        if (result == S_OK && flags == 2u)
            InterlockedExchangePointer(&g_active_occlusion_query, query);
        log_query(query, FV_FLARE_QUERY_ISSUE, query_type, flags, 0, result,
                  UINT32_MAX, (u32)(uintptr_t)__builtin_return_address(0));
        if (result == S_OK && flags == 1u)
            InterlockedCompareExchangePointer(
                &g_active_occlusion_query, NULL, query);
    }
    return result;
}

static HRESULT WINAPI FvQueryGetDataHook(
        void *query, void *data, u32 size, u32 flags) {
    const u32 query_type = g_query_get_type(query);
    const u32 race_time_ms = read_race_time();
    FvDxvkQuerySnapshot snapshot;
    if (query_type == FV_D3DQUERYTYPE_OCCLUSION && race_time_ms == 100)
        snapshot_dxvk_query(query, race_time_ms, &snapshot);
    const HRESULT result = g_query_get_data(query, data, size, flags);
    if (query_type == FV_D3DQUERYTYPE_OCCLUSION && race_time_ms == 100)
        snapshot_dxvk_query_after(&snapshot);
    u32 data_value = UINT32_MAX;
    if (result == S_OK && data != NULL && size >= sizeof(data_value))
        data_value = *(const u32 *)data;
    if (query_type == FV_D3DQUERYTYPE_OCCLUSION) {
        const u32 sequence = log_query(
            query, FV_FLARE_QUERY_GET_DATA, query_type, flags, size,
            result, data_value,
            (u32)(uintptr_t)__builtin_return_address(0));
        if (race_time_ms == 100 && result == S_OK &&
                sequence != UINT32_MAX) {
            InterlockedIncrement(&g_writers);
            if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) != 0) {
                const LONG index =
                    InterlockedIncrement(&g_dxvk_query_snapshot_count) - 1;
                if ((u32)index >= FV_DXVK_QUERY_SNAPSHOT_CAPACITY) {
                    InterlockedIncrement(&g_dxvk_query_snapshot_dropped);
                } else {
                    snapshot.frame_index = (u32)InterlockedCompareExchange(
                        &g_frame_index, 0, 0);
                    snapshot.sequence = sequence;
                    g_dxvk_query_snapshots[index] = snapshot;
                }
            }
            InterlockedDecrement(&g_writers);
        }
    }
    return result;
}

static void install_query_hooks(void *query) {
    if (query == NULL ||
            InterlockedCompareExchange(&g_query_install_status, 5, 4) != 4)
        return;
    void **vtable = *(void ***)query;
    if (vtable == NULL || vtable[4] == NULL || vtable[6] == NULL ||
            vtable[7] == NULL) {
        InterlockedExchange(&g_query_install_status, 6);
        return;
    }
    DWORD old_protect;
    if (!VirtualProtect(&vtable[6], 2 * sizeof(vtable[6]),
                        PAGE_EXECUTE_READWRITE, &old_protect)) {
        InterlockedExchange(&g_query_install_status, 7);
        return;
    }
    g_query_get_type = (FvQueryGetType)vtable[4];
    g_query_issue = (FvQueryIssue)vtable[6];
    g_query_get_data = (FvQueryGetData)vtable[7];
    InterlockedExchangePointer(
        (void *volatile *)&vtable[6], (void *)FvQueryIssueHook);
    InterlockedExchangePointer(
        (void *volatile *)&vtable[7], (void *)FvQueryGetDataHook);
    VirtualProtect(&vtable[6], 2 * sizeof(vtable[6]), old_protect,
                   &old_protect);
    InterlockedExchange(&g_query_install_status, 0);
}

static HRESULT WINAPI FvCreateQueryHook(
        void *device, u32 query_type, void **query) {
    const HRESULT result = g_create_query(device, query_type, query);
    void *created = query == NULL ? NULL : *query;
    if (result == S_OK && created != NULL)
        install_query_hooks(created);
    if (query_type == FV_D3DQUERYTYPE_OCCLUSION)
        log_query(created, FV_FLARE_QUERY_CREATE, query_type, 0, 0, result,
                  UINT32_MAX, (u32)(uintptr_t)__builtin_return_address(0));
    return result;
}

void __attribute__((cdecl)) FvLogFlareState(
        void *record, void *source, u32 visible_intensity_bits) {
    if (record == NULL || source == NULL ||
            InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0) {
        InterlockedDecrement(&g_writers);
        return;
    }

    const u32 race_time_ms = read_race_time();
    if (!trace_clock_in_range(race_time_ms)) {
        InterlockedDecrement(&g_writers);
        return;
    }
    const LONG index = InterlockedIncrement(&g_count) - 1;
    if ((u32)index >= FV_FLARE_CAPTURE_CAPACITY) {
        InterlockedIncrement(&g_dropped);
        InterlockedDecrement(&g_writers);
        return;
    }
    FvFlareState *state = &g_states[index];
    state->record = (u32)(uintptr_t)record;
    state->source = (u32)(uintptr_t)source;
    state->race_time_ms = race_time_ms;
    // LensFlareAdd's rise/fall paths read this exact runtime frame delta.
    state->frame_delta_bits = *(const u32 *)0x00d75408;
    state->previous_intensity_bits = read_u32(record, 0x38);
    state->visible_intensity_bits = visible_intensity_bits;
    stamp_event(&state->frame_index, &state->sequence);
    const u8 *query = (const u8 *)record + 0x48;
    state->query_initialized = read_u32(query, 0x00);
    state->query_samples = read_u32(query, 0x04);
    state->query_generation = read_u32(query, 0x0c);
    for (u32 slot = 0; slot < 4; ++slot) {
        const uintptr_t offset = 0x10 + slot * 0x18;
        state->query_slot_indices[slot] = read_u32(query, offset);
        state->query_slot_generations[slot] = read_u32(query, offset + 0x10);
    }
    state->query_issue_index = read_u32(query, 0x70);
    state->query_read_index = read_u32(query, 0x74);
    state->query_pending_count = read_u32(query, 0x78);
    InterlockedDecrement(&g_writers);
}

void __attribute__((cdecl)) FvLogFlareSubmit(void *record, void *source) {
    if (record == NULL || source == NULL ||
            InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0) {
        InterlockedDecrement(&g_writers);
        return;
    }
    const u32 race_time_ms = read_race_time();
    if (!trace_clock_in_range(race_time_ms)) {
        InterlockedDecrement(&g_writers);
        return;
    }
    const LONG index = InterlockedCompareExchange(&g_submit_count, 0, 0);
    const LONG state_count = InterlockedCompareExchange(&g_count, 0, 0);
    if (index >= state_count || (u32)index >= FV_FLARE_CAPTURE_CAPACITY) {
        InterlockedDecrement(&g_writers);
        return;
    }
    const FvFlareState *state = &g_states[index];
    if (state->record != (u32)(uintptr_t)record ||
            state->source != (u32)(uintptr_t)source ||
            state->race_time_ms != race_time_ms) {
        InterlockedDecrement(&g_writers);
        return;
    }
    if (InterlockedCompareExchange(&g_submit_count, index + 1, index) != index) {
        InterlockedIncrement(&g_submit_dropped);
        InterlockedDecrement(&g_writers);
        return;
    }
    FvFlareSubmit *submit = &g_submissions[index];
    submit->record = (u32)(uintptr_t)record;
    submit->source = (u32)(uintptr_t)source;
    submit->race_time_ms = race_time_ms;
    for (u32 index = 0; index < 6; ++index)
        submit->words[index] = read_u32(record, 0x24 + index * 4);
    stamp_event(&submit->frame_index, &submit->sequence);
    InterlockedDecrement(&g_writers);
}

static HRESULT WINAPI FvDrawPrimitiveHook(
        void *device, u32 primitive_type, u32 start_vertex,
        u32 primitive_count) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) != 0) {
        InterlockedIncrement(&g_writers);
        if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) != 0) {
            const u32 race_time_ms = read_race_time();
            const u32 return_address =
                (u32)(uintptr_t)__builtin_return_address(0);
            void *active_query = InterlockedCompareExchangePointer(
                &g_active_occlusion_query, NULL, NULL);
            if (trace_clock_in_range(race_time_ms) &&
                    (return_address == 0x0098cdceu || active_query != NULL)) {
                u32 world_transform[16] = {0};
                HRESULT world_transform_result = (HRESULT)UINT32_MAX;
                if (active_query != NULL)
                    world_transform_result = g_get_transform(
                        device, 256u, world_transform);
                const LONG index = InterlockedIncrement(&g_draw_count) - 1;
                if ((u32)index >= FV_FLARE_CAPTURE_CAPACITY) {
                    InterlockedIncrement(&g_draw_dropped);
                } else {
                    FvFlareDraw *draw = &g_draws[index];
                    draw->race_time_ms = race_time_ms;
                    draw->primitive_type = primitive_type;
                    draw->start_vertex = start_vertex;
                    draw->primitive_count = primitive_count;
                    draw->return_address = return_address;
                    draw->parent_return_address = UINT32_MAX;
                    const u8 *frame = (const u8 *)
                        __builtin_frame_address(0);
                    draw->parent_return_address = read_u32(frame, 0x24);
                    stamp_event(&draw->frame_index, &draw->sequence);
                    draw->active_query = (u32)(uintptr_t)active_query;
                    draw->world_transform_result =
                        (u32)world_transform_result;
                    for (u32 word = 0; word < 16; ++word)
                        draw->world_transform[word] = world_transform[word];
                }
            }
        }
        InterlockedDecrement(&g_writers);
    }
    return g_draw_primitive(
        device, primitive_type, start_vertex, primitive_count);
}

static HRESULT WINAPI FvPresentHook(
        void *device, const RECT *source, const RECT *destination,
        HWND destination_window, const RGNDATA *dirty_region) {
    const HRESULT result = g_present(
        device, source, destination, destination_window, dirty_region);
    InterlockedIncrement(&g_frame_index);
    return result;
}

void __attribute__((cdecl)) FvInstallFlareDrawHook(void) {
    if (InterlockedCompareExchange(&g_draw_install_status, 5, 4) != 4)
        return;
    void *device = *(void **)0x00d75a5c;
    if (device == NULL) {
        InterlockedExchange(&g_draw_install_status, 3);
        return;
    }
    void **vtable = *(void ***)device;
    if (vtable == NULL || vtable[17] == NULL || vtable[45] == NULL ||
            vtable[81] == NULL ||
            vtable[118] == NULL) {
        InterlockedExchange(&g_draw_install_status, 6);
        return;
    }
    g_get_transform = (FvGetTransform)vtable[45];
    DWORD old_protect;
    if (!VirtualProtect(&vtable[81], sizeof(vtable[81]),
                        PAGE_EXECUTE_READWRITE, &old_protect)) {
        InterlockedExchange(&g_draw_install_status, 7);
        return;
    }
    g_draw_primitive = (FvDrawPrimitive)vtable[81];
    InterlockedExchangePointer(
        (void *volatile *)&vtable[81], (void *)FvDrawPrimitiveHook);
    VirtualProtect(
        &vtable[81], sizeof(vtable[81]), old_protect, &old_protect);
    if (!VirtualProtect(&vtable[17], sizeof(vtable[17]),
                        PAGE_EXECUTE_READWRITE, &old_protect)) {
        InterlockedExchange(&g_draw_install_status, 8);
        return;
    }
    g_present = (FvPresent)vtable[17];
    InterlockedExchangePointer(
        (void *volatile *)&vtable[17], (void *)FvPresentHook);
    VirtualProtect(
        &vtable[17], sizeof(vtable[17]), old_protect, &old_protect);
    if (!VirtualProtect(&vtable[118], sizeof(vtable[118]),
                        PAGE_EXECUTE_READWRITE, &old_protect)) {
        InterlockedExchange(&g_draw_install_status, 9);
        return;
    }
    g_create_query = (FvCreateQuery)vtable[118];
    InterlockedExchangePointer(
        (void *volatile *)&vtable[118], (void *)FvCreateQueryHook);
    VirtualProtect(
        &vtable[118], sizeof(vtable[118]), old_protect, &old_protect);
    InterlockedExchange(&g_draw_install_status, 0);
}

void __attribute__((cdecl)) FvLogFlareQuad(
        void *renderer, u32 return_address, u32 word0, u32 word1, u32 word2,
        u32 word3, u32 word4) {
    if (renderer == NULL ||
            InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0) {
        InterlockedDecrement(&g_writers);
        return;
    }
    const u32 race_time_ms = read_race_time();
    if (trace_clock_in_range(race_time_ms)) {
        const LONG index = InterlockedIncrement(&g_quad_count) - 1;
        if ((u32)index >= FV_FLARE_CAPTURE_CAPACITY) {
            InterlockedIncrement(&g_quad_dropped);
        } else {
            FvFlareQuad *quad = &g_quads[index];
            quad->race_time_ms = race_time_ms;
            quad->renderer = (u32)(uintptr_t)renderer;
            quad->output = (u32)(uintptr_t)read_ptr(renderer, 0xa60);
            quad->return_address = return_address;
            quad->words[0] = word0;
            quad->words[1] = word1;
            quad->words[2] = word2;
            quad->words[3] = word3;
            quad->words[4] = word4;
            quad->prepared_color =
                word1 < sizeof(u32) ? UINT32_MAX :
                *(const u32 *)((const u8 *)(uintptr_t)word1 - sizeof(u32));
            stamp_event(&quad->frame_index, &quad->sequence);
        }
    }
    InterlockedDecrement(&g_writers);
}

void __attribute__((cdecl)) FvLogRace2Offset(
        const u32 *frame, const void *controller, u32 camera_time_ms) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    const u32 race_time_ms = read_race_time();
    if (trace_clock_in_range(race_time_ms)) {
        const LONG index = InterlockedIncrement(&g_race2_offset_count) - 1;
        if ((u32)index >= FV_RACE2_OFFSET_CAPTURE_CAPACITY) {
            InterlockedIncrement(&g_race2_offset_dropped);
        } else {
            FvRace2Offset *offset = &g_race2_offsets[index];
            offset->race_time_ms = race_time_ms;
            offset->offset_x_bits = frame[0x2c / 4];
            offset->offset_z_bits = frame[0x34 / 4];
            offset->length_squared_bits = frame[0x24 / 4];
            for (u32 word = 0; word < 9; ++word)
                offset->tracking_bits[word] = frame[0xa4 / 4 + word];
            offset->distance_bits = read_u32(controller, 0x214);
            offset->gas_value_bits = read_u32(controller, 0x258);
            offset->gas_direction = read_u32(controller, 0x264);
            offset->distance_velocity_bits = read_u32(controller, 0x218);
            offset->camera_time_ms = camera_time_ms;
            offset->gas_transition_start_ms = read_u32(controller, 0x25c);
            offset->controller_pointer = (u32)(uintptr_t)controller;
            offset->target_id = read_u32(controller, 0xb4);
            offset->cached_target_id = read_u32(controller, 0x4d4);
            offset->gas_transition_flag = read_u32(controller, 0x268);
            const BOOL matches_gas_input =
                g_race2_gas_controller == controller &&
                g_race2_gas_time_ms == camera_time_ms;
            offset->gas_active = matches_gas_input ? g_race2_gas_active : 2u;
            offset->gas_pre_value_bits = matches_gas_input
                ? g_race2_gas_pre_value_bits : UINT32_MAX;
            offset->gas_pre_transition_start_ms = matches_gas_input
                ? g_race2_gas_pre_transition_start_ms : UINT32_MAX;
            offset->gas_pre_direction = matches_gas_input
                ? g_race2_gas_pre_direction : UINT32_MAX;
            offset->gas_pre_transition_flag = matches_gas_input
                ? g_race2_gas_pre_transition_flag : UINT32_MAX;
            offset->entry_target_id = matches_gas_input
                ? g_race2_gas_entry_target_id : UINT32_MAX;
            offset->entry_cached_target_id = matches_gas_input
                ? g_race2_gas_entry_cached_target_id : UINT32_MAX;
            offset->entry_gas_transition_start_ms = matches_gas_input
                ? g_race2_gas_entry_transition_start_ms : UINT32_MAX;
            offset->entry_gas_direction = matches_gas_input
                ? g_race2_gas_entry_direction : UINT32_MAX;
            offset->entry_gas_transition_flag = matches_gas_input
                ? g_race2_gas_entry_transition_flag : UINT32_MAX;
            offset->entry_return_address = matches_gas_input
                ? g_race2_gas_entry_return_address : UINT32_MAX;
            offset->controller_vtable = matches_gas_input
                ? g_race2_gas_entry_controller_vtable : UINT32_MAX;
            offset->reset_method = matches_gas_input
                ? g_race2_gas_entry_reset_method : UINT32_MAX;
            offset->last_reset_race_time_ms = matches_gas_input
                ? g_race2_gas_last_reset_race_time_ms : UINT32_MAX;
            offset->last_reset_return_address = matches_gas_input
                ? g_race2_gas_last_reset_return_address : UINT32_MAX;
            offset->reset_count = matches_gas_input
                ? g_race2_gas_reset_count : UINT32_MAX;
            stamp_event(&offset->frame_index, &offset->sequence);
        }
    }
    InterlockedDecrement(&g_writers);
}

void __attribute__((cdecl)) FvLogRace2GasInput(
        const void *controller, u32 camera_time_ms, u32 active) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    g_race2_gas_controller = controller;
    g_race2_gas_time_ms = camera_time_ms;
    g_race2_gas_active = active;
    g_race2_gas_pre_value_bits = read_u32(controller, 0x258);
    g_race2_gas_pre_transition_start_ms = read_u32(controller, 0x25c);
    g_race2_gas_pre_direction = read_u32(controller, 0x264);
    g_race2_gas_pre_transition_flag = read_u32(controller, 0x268);
    const BOOL matches_entry = g_race2_entry_controller == controller;
    g_race2_gas_entry_target_id = matches_entry
        ? g_race2_entry_target_id : UINT32_MAX;
    g_race2_gas_entry_cached_target_id = matches_entry
        ? g_race2_entry_cached_target_id : UINT32_MAX;
    g_race2_gas_entry_transition_start_ms = matches_entry
        ? g_race2_entry_gas_transition_start_ms : UINT32_MAX;
    g_race2_gas_entry_direction = matches_entry
        ? g_race2_entry_gas_direction : UINT32_MAX;
    g_race2_gas_entry_transition_flag = matches_entry
        ? g_race2_entry_gas_transition_flag : UINT32_MAX;
    g_race2_gas_entry_return_address = matches_entry
        ? g_race2_entry_return_address : UINT32_MAX;
    g_race2_gas_entry_controller_vtable = matches_entry
        ? g_race2_entry_controller_vtable : UINT32_MAX;
    g_race2_gas_entry_reset_method = matches_entry
        ? g_race2_entry_reset_method : UINT32_MAX;
    const BOOL matches_reset = g_race2_reset_controller == controller;
    g_race2_gas_last_reset_race_time_ms = matches_reset
        ? g_race2_reset_race_time_ms : UINT32_MAX;
    g_race2_gas_last_reset_return_address = matches_reset
        ? g_race2_reset_return_address : UINT32_MAX;
    g_race2_gas_reset_count = matches_reset
        ? (u32)InterlockedCompareExchange(&g_race2_reset_count, 0, 0) : 0u;
    InterlockedDecrement(&g_writers);
}

void __attribute__((cdecl)) FvLogRace2Reset(
        const void *controller, u32 return_address) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    g_race2_reset_controller = controller;
    g_race2_reset_race_time_ms = read_race_time();
    g_race2_reset_return_address = return_address;
    InterlockedIncrement(&g_race2_reset_count);
    InterlockedDecrement(&g_writers);
}

void __attribute__((cdecl)) FvLogRace2Entry(
        const void *controller, u32 return_address) {
    if (InterlockedCompareExchange(&g_capture_enabled, 1, 1) == 0)
        return;
    InterlockedIncrement(&g_writers);
    g_race2_entry_controller = controller;
    g_race2_entry_target_id = read_u32(controller, 0xb4);
    g_race2_entry_cached_target_id = read_u32(controller, 0x4d4);
    g_race2_entry_gas_transition_start_ms = read_u32(controller, 0x25c);
    g_race2_entry_gas_direction = read_u32(controller, 0x264);
    g_race2_entry_gas_transition_flag = read_u32(controller, 0x268);
    g_race2_entry_return_address = return_address;
    g_race2_entry_controller_vtable = read_u32(controller, 0);
    g_race2_entry_reset_method = read_u32(
        (const void *)(uintptr_t)g_race2_entry_controller_vtable, 0x90);
    InterlockedDecrement(&g_writers);
}

// Runtime 0x0097cbb7 is the non-indexed triangle-list branch immediately
// before it derives primitive count from the submitted vertex count. Use its
// live device to install the API hook without polling a transient global.
__attribute__((naked)) static void FvFlareDrawHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "call _FvInstallFlareDrawHook\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "movl 0x00d75a5c, %ecx\n"
        "jmp *_g_draw_return\n");
}

// Runtime 0x0098be70 expands one authored sprite into six 36-byte vertices.
// Record its five input words before replaying the displaced output load.
__attribute__((naked)) static void FvFlareQuadHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "leal 144(%esp), %ebx\n"
        "movl 132(%esp), %eax\n"
        "pushl 20(%ebx)\n"
        "pushl 16(%ebx)\n"
        "pushl 12(%ebx)\n"
        "pushl 8(%ebx)\n"
        "pushl 4(%ebx)\n"
        "pushl (%ebx)\n"
        "pushl %eax\n"
        "call _FvLogFlareQuad\n"
        "addl $28, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "movl 0xa60(%ecx), %eax\n"
        "jmp *_g_quad_return\n");
}

// Runtime LensFlareAdd 0x009595b5 has computed visibility in [esp+0x60]
// but has not published it to [esi+0x38]. Preserve the complete x87 state
// around the probe before replaying the displaced flds/mov instructions.
__attribute__((naked)) static void FvFlareStateHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "movl 112(%esp), %eax\n"
        "movl 108(%esp), %edx\n"
        "movl 240(%esp), %ebx\n"
        "pushl %ebx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call _FvLogFlareState\n"
        "addl $12, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "flds 0x60(%esp)\n"
        "movl %edi, %ecx\n"
        "jmp *_g_flare_return\n");
}

// LensFlareAdd returns immediately after populating record words 0x24..0x38.
// Capture them before replaying the complete native epilogue.
__attribute__((naked)) static void FvFlareSubmitHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "movl 112(%esp), %eax\n"
        "movl 108(%esp), %edx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call _FvLogFlareSubmit\n"
        "addl $8, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "popl %edi\n"
        "popl %esi\n"
        "popl %ebp\n"
        "popl %ebx\n"
        "addl $0x48, %esp\n"
        "ret $0x14\n");
}

// Modded runtime Race2 reset implementation 0x0045d0f0.
__attribute__((naked)) static void FvRace2ResetHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "movl 132(%esp), %eax\n"
        "movl 144(%esp), %edx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call _FvLogRace2Reset\n"
        "addl $8, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "subl $0xc, %esp\n"
        "pushl %ebx\n"
        "pushl %ebp\n"
        "jmp *_g_race2_reset_return\n");
}

// Modded runtime Race2 update 0x0045e06a has resolved its target object but
// has not yet compared the cached target identifier.
__attribute__((naked)) static void FvRace2EntryHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "movl 124(%esp), %eax\n"
        "movl 552(%esp), %edx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call _FvLogRace2Entry\n"
        "addl $8, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "movl 0x4d4(%ebx), %ecx\n"
        "jmp *_g_race2_entry_return\n");
}

// Modded runtime Race2 update 0x0045e58f has resolved its gas-active input.
__attribute__((naked)) static void FvRace2GasInputHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "movl 136(%esp), %eax\n"
        "movl 108(%esp), %edx\n"
        "movl 124(%esp), %ecx\n"
        "pushl %eax\n"
        "pushl %edx\n"
        "pushl %ecx\n"
        "call _FvLogRace2GasInput\n"
        "addl $12, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "pushl %edi\n"
        "pushl %eax\n"
        "leal 0x248(%ebx), %ecx\n"
        "jmp *_g_race2_gas_input_return\n");
}

// Modded runtime Race2 update 0x0045eb43 has clamped its horizontal
// offset.
__attribute__((naked)) static void FvRace2OffsetHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "subl $108, %esp\n"
        "fnsave (%esp)\n"
        "leal 144(%esp), %eax\n"
        "pushl %edi\n"
        "pushl %ebx\n"
        "pushl %eax\n"
        "call _FvLogRace2Offset\n"
        "addl $12, %esp\n"
        "frstor (%esp)\n"
        "addl $108, %esp\n"
        "popal\n"
        "popfl\n"
        "leal 0xa4(%esp), %eax\n"
        "jmp *_g_race2_offset_return\n");
}

static DWORD WINAPI install_and_capture(void *unused) {
    (void)unused;
    const u8 expected[] = {0xd9, 0x44, 0x24, 0x60, 0x8b, 0xcf};
    u8 *target = (u8 *)g_executable + 0x5595b5;
    const u8 submit_expected[] = {
        0x5f, 0x5e, 0x5d, 0x5b, 0x83, 0xc4, 0x48, 0xc2, 0x14, 0x00,
    };
    u8 *submit_target = (u8 *)g_executable + 0x55971b;
    const u8 draw_expected[] = {0x8b, 0x0d, 0x5c, 0x5a, 0xd7, 0x00};
    u8 *draw_target = (u8 *)g_executable + 0x57cbb7;
    const u8 quad_expected[] = {0x8b, 0x81, 0x60, 0x0a, 0x00, 0x00};
    u8 *quad_target = (u8 *)g_executable + 0x58be70;
    const u8 race2_offset_expected[] = {
        0x8d, 0x84, 0x24, 0xa4, 0x00, 0x00, 0x00,
    };
    u8 *race2_offset_target = (u8 *)g_executable + 0x5eb43;
    const u8 race2_entry_expected[] = {
        0x8b, 0x8b, 0xd4, 0x04, 0x00, 0x00,
    };
    u8 *race2_entry_target = (u8 *)g_executable + 0x5e06a;
    const u8 race2_reset_expected[] = {0x83, 0xec, 0x0c, 0x53, 0x55};
    u8 *race2_reset_target = (u8 *)g_executable + 0x5d0f0;
    const u8 race2_gas_input_expected[] = {
        0x57, 0x50, 0x8d, 0x8b, 0x48, 0x02, 0x00, 0x00,
    };
    u8 *race2_gas_input_target = (u8 *)g_executable + 0x5e58f;
    u32 install_status = 0;
    if (memcmp(target, expected, sizeof(expected)) != 0) {
        install_status = 1;
    } else {
        g_flare_return = target + sizeof(expected);
        DWORD old_protect;
        if (!VirtualProtect(target, sizeof(expected), PAGE_EXECUTE_READWRITE,
                            &old_protect)) {
            install_status = 2;
        } else {
            target[0] = 0xe9;
            *(int32_t *)(target + 1) =
                (int32_t)((u8 *)FvFlareStateHook - (target + 5));
            target[5] = 0x90;
            FlushInstructionCache(GetCurrentProcess(), target, sizeof(expected));
            VirtualProtect(target, sizeof(expected), old_protect, &old_protect);
            if (memcmp(submit_target, submit_expected,
                       sizeof(submit_expected)) != 0) {
                install_status = 3;
            } else if (!VirtualProtect(
                           submit_target, sizeof(submit_expected),
                           PAGE_EXECUTE_READWRITE, &old_protect)) {
                install_status = 4;
            } else {
                submit_target[0] = 0xe9;
                *(int32_t *)(submit_target + 1) =
                    (int32_t)((u8 *)FvFlareSubmitHook - (submit_target + 5));
                for (u32 index = 5; index < sizeof(submit_expected); ++index)
                    submit_target[index] = 0x90;
                FlushInstructionCache(
                    GetCurrentProcess(), submit_target, sizeof(submit_expected));
                VirtualProtect(submit_target, sizeof(submit_expected),
                               old_protect, &old_protect);
            }
        }
    }

    if (memcmp(draw_target, draw_expected, sizeof(draw_expected)) != 0) {
        InterlockedExchange(&g_draw_install_status, 1);
    } else {
        g_draw_return = draw_target + sizeof(draw_expected);
        DWORD old_protect;
        if (!VirtualProtect(draw_target, sizeof(draw_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            InterlockedExchange(&g_draw_install_status, 2);
        } else {
            draw_target[0] = 0xe9;
            *(int32_t *)(draw_target + 1) =
                (int32_t)((u8 *)FvFlareDrawHook - (draw_target + 5));
            draw_target[5] = 0x90;
            FlushInstructionCache(
                GetCurrentProcess(), draw_target, sizeof(draw_expected));
            VirtualProtect(draw_target, sizeof(draw_expected), old_protect,
                           &old_protect);
        }
    }
    if (memcmp(quad_target, quad_expected, sizeof(quad_expected)) != 0) {
        InterlockedExchange(&g_quad_install_status, 1);
    } else {
        g_quad_return = quad_target + sizeof(quad_expected);
        DWORD old_protect;
        if (!VirtualProtect(quad_target, sizeof(quad_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            InterlockedExchange(&g_quad_install_status, 2);
        } else {
            quad_target[0] = 0xe9;
            *(int32_t *)(quad_target + 1) =
                (int32_t)((u8 *)FvFlareQuadHook - (quad_target + 5));
            quad_target[5] = 0x90;
            FlushInstructionCache(
                GetCurrentProcess(), quad_target, sizeof(quad_expected));
            VirtualProtect(quad_target, sizeof(quad_expected), old_protect,
                           &old_protect);
            InterlockedExchange(&g_quad_install_status, 0);
        }
    }
    if (memcmp(race2_reset_target, race2_reset_expected,
               sizeof(race2_reset_expected)) != 0 ||
        memcmp(race2_entry_target, race2_entry_expected,
               sizeof(race2_entry_expected)) != 0 ||
        memcmp(race2_gas_input_target, race2_gas_input_expected,
               sizeof(race2_gas_input_expected)) != 0 ||
        memcmp(race2_offset_target, race2_offset_expected,
               sizeof(race2_offset_expected)) != 0) {
        InterlockedExchange(&g_race2_offset_install_status, 1);
    } else {
        InterlockedExchange(&g_race2_offset_install_status, 0);
        g_race2_reset_return =
                race2_reset_target + sizeof(race2_reset_expected);
        g_race2_entry_return =
                race2_entry_target + sizeof(race2_entry_expected);
        g_race2_gas_input_return =
                race2_gas_input_target + sizeof(race2_gas_input_expected);
        g_race2_offset_return =
                race2_offset_target + sizeof(race2_offset_expected);
        DWORD old_protect;
        if (!VirtualProtect(race2_reset_target,
                            sizeof(race2_reset_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            InterlockedExchange(&g_race2_offset_install_status, 2);
        } else {
            race2_reset_target[0] = 0xe9;
            *(int32_t *)(race2_reset_target + 1) =
                (int32_t)((u8 *)FvRace2ResetHook -
                          (race2_reset_target + 5));
            FlushInstructionCache(GetCurrentProcess(), race2_reset_target,
                                  sizeof(race2_reset_expected));
            VirtualProtect(race2_reset_target, sizeof(race2_reset_expected),
                           old_protect, &old_protect);
        }
        if (g_race2_offset_install_status != 0 ||
            !VirtualProtect(race2_entry_target,
                            sizeof(race2_entry_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            if (g_race2_offset_install_status != 2)
                InterlockedExchange(&g_race2_offset_install_status, 3);
        } else {
            race2_entry_target[0] = 0xe9;
            *(int32_t *)(race2_entry_target + 1) =
                (int32_t)((u8 *)FvRace2EntryHook -
                          (race2_entry_target + 5));
            race2_entry_target[5] = 0x90;
            FlushInstructionCache(GetCurrentProcess(), race2_entry_target,
                                  sizeof(race2_entry_expected));
            VirtualProtect(race2_entry_target, sizeof(race2_entry_expected),
                           old_protect, &old_protect);
        }
        if (g_race2_offset_install_status != 0 ||
            !VirtualProtect(race2_gas_input_target,
                            sizeof(race2_gas_input_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            if (g_race2_offset_install_status != 2 &&
                g_race2_offset_install_status != 3)
                InterlockedExchange(&g_race2_offset_install_status, 4);
        } else {
            race2_gas_input_target[0] = 0xe9;
            *(int32_t *)(race2_gas_input_target + 1) =
                (int32_t)((u8 *)FvRace2GasInputHook -
                          (race2_gas_input_target + 5));
            for (u32 index = 5; index < sizeof(race2_gas_input_expected);
                 ++index)
                race2_gas_input_target[index] = 0x90;
            FlushInstructionCache(GetCurrentProcess(), race2_gas_input_target,
                                  sizeof(race2_gas_input_expected));
            VirtualProtect(race2_gas_input_target,
                           sizeof(race2_gas_input_expected), old_protect,
                           &old_protect);
        }
        if (g_race2_offset_install_status != 0 ||
            !VirtualProtect(race2_offset_target,
                            sizeof(race2_offset_expected),
                            PAGE_EXECUTE_READWRITE, &old_protect)) {
            if (g_race2_offset_install_status != 2 &&
                g_race2_offset_install_status != 3 &&
                g_race2_offset_install_status != 4)
                InterlockedExchange(&g_race2_offset_install_status, 5);
        } else {
            race2_offset_target[0] = 0xe9;
            *(int32_t *)(race2_offset_target + 1) =
                (int32_t)((u8 *)FvRace2OffsetHook -
                          (race2_offset_target + 5));
            race2_offset_target[5] = 0x90;
            race2_offset_target[6] = 0x90;
            FlushInstructionCache(GetCurrentProcess(), race2_offset_target,
                                  sizeof(race2_offset_expected));
            VirtualProtect(race2_offset_target,
                           sizeof(race2_offset_expected), old_protect,
                           &old_protect);
            InterlockedExchange(&g_race2_offset_install_status, 0);
        }
    }
    WaitForSingleObject(g_flush_event, INFINITE);
    InterlockedExchange(&g_capture_enabled, 0);
    while (InterlockedCompareExchange(&g_writers, 0, 0) != 0)
        Sleep(0);
    HANDLE output = CreateFileA(
        g_capture_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (output == INVALID_HANDLE_VALUE)
        return 3;
    u32 count = (u32)g_count;
    if (count > FV_FLARE_CAPTURE_CAPACITY)
        count = FV_FLARE_CAPTURE_CAPACITY;
    u32 submit_count = (u32)g_submit_count;
    if (submit_count > FV_FLARE_CAPTURE_CAPACITY)
        submit_count = FV_FLARE_CAPTURE_CAPACITY;
    u32 draw_count = (u32)g_draw_count;
    if (draw_count > FV_FLARE_CAPTURE_CAPACITY)
        draw_count = FV_FLARE_CAPTURE_CAPACITY;
    u32 quad_count = (u32)g_quad_count;
    if (quad_count > FV_FLARE_CAPTURE_CAPACITY)
        quad_count = FV_FLARE_CAPTURE_CAPACITY;
    u32 query_count = (u32)g_query_count;
    if (query_count > FV_FLARE_QUERY_CAPTURE_CAPACITY)
        query_count = FV_FLARE_QUERY_CAPTURE_CAPACITY;
    u32 race2_offset_count = (u32)g_race2_offset_count;
    if (race2_offset_count > FV_RACE2_OFFSET_CAPTURE_CAPACITY)
        race2_offset_count = FV_RACE2_OFFSET_CAPTURE_CAPACITY;
    u32 dxvk_query_snapshot_count = (u32)g_dxvk_query_snapshot_count;
    if (dxvk_query_snapshot_count > FV_DXVK_QUERY_SNAPSHOT_CAPACITY)
        dxvk_query_snapshot_count = FV_DXVK_QUERY_SNAPSHOT_CAPACITY;
    const u32 header[] = {
        FV_FLARE_CAPTURE_MAGIC, 22u, install_status, count, submit_count,
        (u32)g_dropped, (u32)g_submit_dropped,
        (u32)g_draw_install_status,
        draw_count, (u32)g_draw_dropped,
        (u32)g_quad_install_status,
        quad_count, (u32)g_quad_dropped,
        (u32)g_query_install_status,
        query_count, (u32)g_query_dropped,
        (u32)g_race2_offset_install_status,
        race2_offset_count, (u32)g_race2_offset_dropped,
        dxvk_query_snapshot_count, (u32)g_dxvk_query_snapshot_dropped,
    };
    DWORD written;
    WriteFile(output, header, sizeof(header), &written, NULL);
    WriteFile(output, g_states, count * sizeof(g_states[0]), &written, NULL);
    WriteFile(output, g_submissions,
              submit_count * sizeof(g_submissions[0]), &written, NULL);
    WriteFile(output, g_draws, draw_count * sizeof(g_draws[0]), &written, NULL);
    WriteFile(output, g_quads, quad_count * sizeof(g_quads[0]), &written, NULL);
    WriteFile(output, g_queries, query_count * sizeof(g_queries[0]), &written,
              NULL);
    WriteFile(output, g_race2_offsets,
              race2_offset_count * sizeof(g_race2_offsets[0]), &written, NULL);
    WriteFile(output, g_dxvk_query_snapshots,
              dxvk_query_snapshot_count * sizeof(g_dxvk_query_snapshots[0]),
              &written, NULL);
    CloseHandle(output);
    return install_status;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        g_executable = GetModuleHandleA(NULL);
        char end_ms[32];
        const DWORD length = GetEnvironmentVariableA(
                "FV_FLARE_TRACE_END_MS", end_ms, sizeof(end_ms));
        if (length > 0 && length < sizeof(end_ms)) {
            char *tail = NULL;
            const unsigned long value = strtoul(end_ms, &tail, 10);
            if (tail != end_ms && *tail == '\0') g_trace_end_ms = (u32)value;
        }
        const DWORD begin_length = GetEnvironmentVariableA(
                "FV_FLARE_TRACE_BEGIN_MS", end_ms, sizeof(end_ms));
        if (begin_length > 0 && begin_length < sizeof(end_ms)) {
            char *tail = NULL;
            const unsigned long value = strtoul(end_ms, &tail, 10);
            if (tail != end_ms && *tail == '\0') g_trace_begin_ms = (u32)value;
        }
        if (GetEnvironmentVariableA(
                "FV_FLARE_STATE_TRACE_PATH", g_capture_path,
                sizeof(g_capture_path)) == 0)
            return FALSE;
        g_flush_event = CreateEventA(NULL, FALSE, FALSE, FV_FLARE_FLUSH_EVENT);
        if (g_flush_event == NULL)
            return FALSE;
        HANDLE thread = CreateThread(NULL, 0, install_and_capture, NULL, 0, NULL);
        if (thread != NULL)
            CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH && g_flush_event != NULL) {
        CloseHandle(g_flush_event);
        g_flush_event = NULL;
    }
    return TRUE;
}

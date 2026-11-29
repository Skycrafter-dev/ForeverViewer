#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;

static HANDLE g_log = INVALID_HANDLE_VALUE;
static HMODULE g_executable;
static volatile LONG g_index;
static volatile LONG g_random_index;
static volatile LONG g_vehicle_gate_seen;
static BOOL g_random_state_only;
static void *g_vehicle;
volatile u32 g_async_blend;
static volatile LONG g_schedule_index;
static void *g_first_schedule_group;
static u32 g_presentation_index;
void *g_emit_one_part_continuation;
void *g_schedule_continuation;
void *g_async_continuation;
void *g_birth_params_continuation;
void *g_draw_update_continuation;

typedef void *(__attribute__((cdecl)) *GetPtdFunction)(void);

static u32 read_u32(const void *base, uintptr_t offset) {
    return *(const u32 *)((const u8 *)base + offset);
}

static void *read_ptr(const void *base, uintptr_t offset) {
    return *(void *const *)((const u8 *)base + offset);
}

void __attribute__((cdecl)) FvLogParticleGate(
        void *emitter, u32 active, void *vehicle, void *definition) {
    const void *return_address = __builtin_return_address(0);
    (void)return_address;
    if (g_log == INVALID_HANDLE_VALUE || vehicle == NULL || definition == NULL)
        return;

    InterlockedExchange(&g_vehicle_gate_seen, 1);
    g_vehicle = vehicle;
    if (g_random_state_only)
        return;

    void *sample_window = read_ptr(vehicle, 0x28);
    void *timer_owner = *(void **)0x00d731e0;
    void *timer = timer_owner == NULL ? NULL : read_ptr(timer_owner, 0x14);
    if (timer == NULL && timer_owner != NULL)
        timer = (u8 *)timer_owner + 0xa0;
    if (sample_window == NULL || timer == NULL)
        return;

    const LONG index = InterlockedIncrement(&g_index) - 1;
    char line[320];
    const int length = snprintf(
        line, sizeof(line),
        "FV_PARTICLE_EMITTER_ACTIVE %ld %ld 0x%08lx 0x%08lx 0x%08lx "
        "%lu %lu %lu %lu %lu %lu %lu\n",
        (long)index, (long)(index / 18 + 1), (unsigned long)(uintptr_t)vehicle,
        (unsigned long)(uintptr_t)definition, (unsigned long)(uintptr_t)emitter,
        (unsigned long)read_u32(definition, 0x14),
        (unsigned long)read_u32(definition, 0x30), (unsigned long)active,
        (unsigned long)read_u32(timer, 0x14),
        (unsigned long)read_u32(sample_window, 0x48),
        (unsigned long)read_u32(sample_window, 0x4c),
        (unsigned long)read_u32(sample_window, 0x18));
    if (length > 0) {
        DWORD written;
        WriteFile(g_log, line, (DWORD)length, &written, NULL);
    }
}

static void FvLogParticleWaterSource(LONG index, u32 clock, const void *vehicle) {
    const void *item = read_ptr(vehicle, 0x28);
    if (item == NULL) return;
    const void *solid = read_ptr(item, 0x14);
    const u8 *getter = read_ptr(read_ptr(vehicle, 0), 0x198);
    // The native inline async-state accessor is lea eax,[ecx+offset]; ret.
    // Decode its displacement rather than assuming the vehicle subclass.
    if (solid == NULL || getter == NULL || getter[0] != 0x8d || getter[1] != 0x81 || getter[6] != 0xc3)
        return;
    const u32 offset = read_u32(getter, 2);
    const void *state = (const u8 *)vehicle + offset;
    char source[640];
    int size = snprintf(source, sizeof(source), "FV_PARTICLE_WATER_SOURCE %ld %lu %08lx",
            (long)index, (unsigned long)clock, (unsigned long)offset);
    for (u32 i = 0; i < 3; ++i)
        size += snprintf(source + size, sizeof(source) - size, " %08lx",
                (unsigned long)read_u32(solid, 0x50 + i * 4));
    for (u32 i = 0; i < 12; ++i)
        size += snprintf(source + size, sizeof(source) - size, " %08lx",
                (unsigned long)read_u32(state, 0x34 + i * 4));
    size += snprintf(source + size, sizeof(source) - size, "\n");
    DWORD written;
    WriteFile(g_log, source, (DWORD)size, &written, NULL);
}

void __attribute__((cdecl)) FvLogParticleSchedule(
        void *record, void *group, u32 emitter, u32 clock,
        const void *params) {
    if (g_log == INVALID_HANDLE_VALUE || !g_vehicle_gate_seen) return;
    unsigned short control_word;
    __asm__ volatile("fnstcw %0" : "=m" (control_word));
    const void *type = read_ptr(group, 0x0c);
    char line[1800];
    int length = snprintf(line, sizeof(line),
        "FV_PARTICLE_SCHEDULE_INPUT %ld %08lx %08lx %lu %lu %lu %lu %08lx",
        (long)(InterlockedIncrement(&g_schedule_index) - 1),
        (unsigned long)(uintptr_t)group, (unsigned long)(uintptr_t)type,
        (unsigned long)emitter, (unsigned long)clock,
        (unsigned long)read_u32(type, 0x7c),
        (unsigned long)read_u32(group, 0), (unsigned long)g_async_blend);
    // The 64-byte emitter record includes last emitted frame, clock and
    // activation pending. SEmitParams is the exact 88-byte async input.
    for (u32 i = 0; i < 16; ++i)
        length += snprintf(line + length, sizeof(line) - length, " %08lx",
                           (unsigned long)read_u32(record, i * 4));
    for (u32 i = 0; i < 22; ++i)
        length += snprintf(line + length, sizeof(line) - length, " %08lx",
                           (unsigned long)read_u32(params, i * 4));
    const void *emitter_ptr = read_ptr(record, 0);
    const void *window = read_ptr(g_vehicle, 0x28);
    void *timer_owner = *(void **)0x00d731e0;
    void *timer = read_ptr(timer_owner, 0x14);
    if (timer == NULL) timer = (u8 *)timer_owner + 0xa0;
    if (g_first_schedule_group == NULL) g_first_schedule_group = group;
    if (group == g_first_schedule_group && emitter == 0) {
        char paint[640];
        int size = snprintf(paint, sizeof(paint),
            "FV_PARTICLE_PRESENTATION %lu %lu %lu %lu %lu %08lx",
            (unsigned long)g_presentation_index++, (unsigned long)clock,
            (unsigned long)read_u32(timer, 0x14),
            (unsigned long)read_u32(window, 0x48),
            (unsigned long)read_u32(window, 0x4c),
            (unsigned long)g_async_blend);
        // ComputeAsyncState blends SVehicleCarState at +2f8 and +3a0.
        // Retain the complete source frames, not a UI race-time inference.
        for (u32 state = 0; state < 2; ++state)
            for (u32 word = 0; word < 12; ++word)
                size += snprintf(paint + size, sizeof(paint) - size, " %08lx",
                    (unsigned long)read_u32(g_vehicle,
                        0x2f8 + state * 0xa8 + 0x34 + word * 4));
        size += snprintf(paint + size, sizeof(paint) - size, "\n");
        DWORD written;
        WriteFile(g_log, paint, (DWORD)size, &written, NULL);
        const void *corpuses = read_ptr(window, 0x38);
        const void *corpus = corpuses == NULL ? NULL : read_ptr(corpuses, 0);
        const void *dyna = corpus == NULL ? NULL : read_ptr(corpus, 0x58);
        if (dyna != NULL) {
            size = snprintf(paint, sizeof(paint), "FV_PARTICLE_SOURCE_WINDOW %lu %08lx",
                    (unsigned long)(g_presentation_index - 1),
                    (unsigned long)read_u32((const void *)0x00d6767c, 0));
            const void *frames[3] = {read_ptr(dyna, 0x328),
                                    read_ptr(dyna, 0x32c), corpus};
            for (u32 frame = 0; frame < 3; ++frame)
                for (u32 word = 0; word < 12; ++word)
                    size += snprintf(paint + size, sizeof(paint) - size, " %08lx",
                        (unsigned long)read_u32(frames[frame],
                            (frame == 2 ? 0x18 : 0x10) + word * 4));
            size += snprintf(paint + size, sizeof(paint) - size, "\n");
            WriteFile(g_log, paint, (DWORD)size, &written, NULL);
        }
    }
    length += snprintf(line + length, sizeof(line) - length,
        " %lu %lu %lu %lu %lu %lu %lu\n",
        (unsigned long)read_u32(emitter_ptr, 0x84),
        (unsigned long)read_u32(emitter_ptr, 0x8c),
        (unsigned long)read_u32(timer, 0x14),
        (unsigned long)read_u32(window, 0x48),
        (unsigned long)read_u32(window, 0x4c),
        (unsigned long)read_u32(window, 0x18),
        (unsigned long)control_word);
    DWORD written;
    WriteFile(g_log, line, (DWORD)length, &written, NULL);
    if (read_u32(type, 0x7c) == 3 && read_u32(emitter_ptr, 0x8c))
        FvLogParticleWaterSource(g_schedule_index - 1, clock, g_vehicle);
}

__attribute__((naked)) static void FvParticleScheduleHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "leal 0x74(%esp), %eax\n"
        "pushl %eax\n"
        "pushl %ebp\n"
        "pushl %ebx\n"
        "pushl %edi\n"
        "pushl %esi\n"
        "call _FvLogParticleSchedule\n"
        "addl $20, %esp\n"
        "popal\n"
        "popfl\n"
        "flds 0x44(%esp)\n"
        "flds 0x74(%esp)\n"
        "jmp *_g_schedule_continuation\n");
}

__attribute__((naked)) static void FvParticleAsyncBlendHook(void) {
    __asm__(
        "pushl %eax\n"
        "movl 0x14(%esp), %eax\n"
        "movl %eax, _g_async_blend\n"
        "popl %eax\n"
        "leal 0x2e8(%ebp), %ecx\n"
        "jmp *_g_async_continuation\n");
}

void __attribute__((cdecl)) FvLogParticleRandomState(
        void *group, void *owner, void *argument, u32 clock, u32 emitter,
        const void *emit_params) {
    if (g_log == INVALID_HANDLE_VALUE || !g_vehicle_gate_seen)
        return;

    GetPtdFunction getptd =
        (GetPtdFunction)((u8 *)g_executable + 0x50a2);
    const u32 *ptd = (const u32 *)getptd();
    if (ptd == NULL)
        return;
    const LONG index = InterlockedIncrement(&g_random_index) - 1;
    char line[128];
    const int length = snprintf(
        line, sizeof(line),
        "FV_PARTICLE_RANDOM_STATE %ld 0x%08lx 0x%08lx 0x%08lx 0x%08lx\n",
        (long)index, (unsigned long)ptd[5],
        (unsigned long)(uintptr_t)group, (unsigned long)(uintptr_t)owner,
        (unsigned long)(uintptr_t)argument);
    if (length > 0) {
        DWORD written;
        WriteFile(g_log, line, (DWORD)length, &written, NULL);
    }
    // Keep the logger integer-only: floating formatting would clobber the
    // caller's live x87 state. Consumers decode these binary32 words offline.
    // The saved ESI is caller state, not SGroup. GroupEmitOnePart resolves
    // manager+0x38's 0x2c-byte entries using its first stack argument.
    const u32 group_id = (u32)(uintptr_t)argument;
    const void *native_group = (void *)(uintptr_t)(read_u32(owner, 0x3c) + group_id * 0x2c);
    const u32 type = read_u32(native_group, 0x0c);
    const u32 count = read_u32(native_group, 0);
    const u32 parts = read_u32(native_group, 4);
    u32 alive = 0;
    const u32 multi = read_u32((const void *)(uintptr_t)type, 0x14) == 1;
    for (u32 i = 0; i < count; ++i) {
        const void *part = (const void *)(uintptr_t)(parts + i * 148);
        const u32 birth = read_u32(part, 0), death = read_u32(part, 4);
        if (birth <= clock && (multi ? clock <= death : clock < death)) ++alive;
    }
    char detail[512];
    const int detail_length = snprintf(detail, sizeof(detail),
        "FV_PARTICLE_GROUP_STATS %ld 0x%08lx 0x%08lx %lu %lu %lu %lu %lu "
        "%08lx %08lx %08lx %08lx %08lx %08lx %08lx\n",
        (long)index, (unsigned long)(uintptr_t)native_group, (unsigned long)type,
        (unsigned long)emitter, (unsigned long)clock, (unsigned long)count,
        (unsigned long)alive, (unsigned long)read_u32((void *)(uintptr_t)type, 0x7c),
        (unsigned long)read_u32((void *)(uintptr_t)type, 0xbc),
        (unsigned long)read_u32((void *)(uintptr_t)type, 0xc0),
        (unsigned long)read_u32((void *)(uintptr_t)type, 0x84),
        (unsigned long)read_u32(emit_params, 0x24),
        (unsigned long)read_u32(emit_params, 0x28),
        (unsigned long)read_u32(emit_params, 0x2c),
        (unsigned long)read_u32(emit_params, 0x48));
    if (detail_length > 0) {
        DWORD written;
        WriteFile(g_log, detail, (DWORD)detail_length, &written, NULL);
    }
}

void __attribute__((cdecl)) FvLogParticleBirthParams(const void *part) {
    if (g_log == INVALID_HANDLE_VALUE || !g_vehicle_gate_seen) return;
    // Integer-only, after PartInit/precalculated-state copy and before links.
    char line[512];
    int length = snprintf(line, sizeof(line), "FV_PARTICLE_BIRTH_PARAMS %ld",
            (long)(g_random_index - 1));
    for (u32 i = 0; i < 37; ++i)
        length += snprintf(line + length, sizeof(line) - length, " %08lx",
                (unsigned long)read_u32(part, i * 4));
    line[length++] = '\n';
    DWORD written;
    WriteFile(g_log, line, (DWORD)length, &written, NULL);
}

__attribute__((naked)) static void FvParticleBirthParamsHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "pushl %ebx\n"
        "call _FvLogParticleBirthParams\n"
        "addl $4, %esp\n"
        "popal\n"
        "popfl\n"
        "movl 0x80(%ebx), %eax\n"
        "jmp *_g_birth_params_continuation\n");
}

void __attribute__((cdecl)) FvLogParticleDrawUpdate(const void *owner, u32 group_id, u32 clock) {
    if (g_log == INVALID_HANDLE_VALUE || !g_vehicle_gate_seen) return;
    const void *group = (const u8 *)read_ptr(owner, 0x3c) + group_id * 0x2c;
    const void *type = read_ptr(group, 0x0c);
    char line[160];
    const int length = snprintf(line, sizeof(line),
            "FV_PARTICLE_DRAW_UPDATE %08lx %lu %lu %lu %lu\n",
            (unsigned long)(uintptr_t)group, (unsigned long)clock,
            (unsigned long)read_u32(group, 0),
            (unsigned long)read_u32(type, 0x7c),
            (unsigned long)read_u32(type, 0x10));
    DWORD written;
    WriteFile(g_log, line, (DWORD)length, &written, NULL);
}

__attribute__((naked)) static void FvParticleDrawUpdateHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "movl 40(%esp), %eax\n"
        "movl 44(%esp), %edx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "pushl %ecx\n"
        "call _FvLogParticleDrawUpdate\n"
        "addl $12, %esp\n"
        "popal\n"
        "popfl\n"
        "subl $0x7c, %esp\n"
        "pushl %ebx\n"
        "movl 0x84(%esp), %ebx\n"
        "jmp *_g_draw_update_continuation\n");
}

// SetIsActive is thirteen bytes and only stores its integer argument. The
// wrapper preserves the native ABI while exposing the caller-owned gate data.
__attribute__((naked)) static void FvParticleSetActiveHook(void) {
    __asm__(
        "cmpl $0x007cc33a, (%esp)\n"
        "jne 1f\n"
        "pushfl\n"
        "pushal\n"
        "movl 24(%esp), %eax\n"
        "movl 40(%esp), %edx\n"
        "movl 8(%esp), %ebx\n"
        "movl 76(%esp), %esi\n"
        "pushl %esi\n"
        "pushl %ebx\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call _FvLogParticleGate\n"
        "addl $16, %esp\n"
        "popal\n"
        "popfl\n"
        "1:\n"
        "movl 4(%esp), %eax\n"
        "movl %eax, 0x8c(%ecx)\n"
        "ret $4\n");
}

// GroupEmitOnePart consumes the shared CRT stream after its eight-byte
// prologue. Preserved ESI owns the emitter group; ECX is the shared owner and
// the first stack argument is the emission flag. Record them only after the
// local vehicle gate, then replay the prologue before continuing native code.
__attribute__((naked)) static void FvParticleRandomStateHook(void) {
    __asm__(
        "pushfl\n"
        "pushal\n"
        "movl 40(%esp), %edx\n"
        "movl 24(%esp), %ecx\n"
        "movl 4(%esp), %eax\n"
        "movl 48(%esp), %ebx\n"
        "movl 44(%esp), %esi\n"
        "movl 52(%esp), %edi\n"
        "pushl %edi\n"
        "pushl %esi\n"
        "pushl %ebx\n"
        "pushl %edx\n"
        "pushl %ecx\n"
        "pushl %eax\n"
        "call _FvLogParticleRandomState\n"
        "addl $24, %esp\n"
        "popal\n"
        "popfl\n"
        "subl $0x10, %esp\n"
        "pushl %ebx\n"
        "movl 0x18(%esp), %ebx\n"
        "jmp *_g_emit_one_part_continuation\n");
}

static DWORD install_jump(
        u8 *target, const u8 *expected, u32 size, const void *hook) {
    if (memcmp(target, expected, size) != 0)
        return 1;

    DWORD old_protect;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &old_protect))
        return 2;
    target[0] = 0xe9;
    *(int32_t *)(target + 1) = (int32_t)((const u8 *)hook - (target + 5));
    for (u32 index = 5; index < size; ++index)
        target[index] = 0x90;
    FlushInstructionCache(GetCurrentProcess(), target, size);
    VirtualProtect(target, size, old_protect, &old_protect);
    return 0;
}

static DWORD WINAPI install_hook(void *unused) {
    (void)unused;
    const u8 expected[] = {
        0x8b, 0x44, 0x24, 0x04, 0x89, 0x81, 0x8c, 0x00, 0x00, 0x00,
        0xc2, 0x04, 0x00,
    };
    DWORD result = install_jump(
        (u8 *)g_executable + 0x1693d0, expected, sizeof(expected),
        FvParticleSetActiveHook);
    if (result != 0)
        return result;

    const u8 random_expected[] = {
        0x83, 0xec, 0x10, 0x53, 0x8b, 0x5c, 0x24, 0x18,
    };
    u8 *random_target = (u8 *)g_executable + 0x163900;
    g_emit_one_part_continuation = random_target + sizeof(random_expected);
    result = install_jump(
        random_target, random_expected, sizeof(random_expected),
        FvParticleRandomStateHook);
    if (result != 0) return 10 + result;
    if (GetEnvironmentVariableA("FV_PARTICLE_BIRTH_PARAMS_TRACE", NULL, 0) != 0) {
        const u8 birth_expected[] = {0x8b, 0x83, 0x80, 0x00, 0x00, 0x00};
        u8 *target = (u8 *)g_executable + 0x163a03;
        g_birth_params_continuation = target + sizeof(birth_expected);
        result = install_jump(target, birth_expected, sizeof(birth_expected), FvParticleBirthParamsHook);
        if (result != 0) return 40 + result;
        const u8 draw_expected[] = {0x83, 0xec, 0x7c, 0x53, 0x8b, 0x9c, 0x24, 0x84, 0x00, 0x00, 0x00};
        target = (u8 *)g_executable + 0x168180;
        g_draw_update_continuation = target + sizeof(draw_expected);
        result = install_jump(target, draw_expected, sizeof(draw_expected), FvParticleDrawUpdateHook);
        if (result != 0) return 50 + result;
    }
    if (GetEnvironmentVariableA("FV_PARTICLE_SCHEDULE_TRACE", NULL, 0) != 0) {
        const u8 schedule_expected[] = {0xd9, 0x44, 0x24, 0x44, 0xd9, 0x44, 0x24, 0x74};
        u8 *target = (u8 *)g_executable + 0x164e00;
        g_schedule_continuation = target + sizeof(schedule_expected);
        result = install_jump(target, schedule_expected, sizeof(schedule_expected), FvParticleScheduleHook);
        if (result != 0) return 20 + result;
        const u8 async_expected[] = {0x8d, 0x8d, 0xe8, 0x02, 0x00, 0x00};
        target = (u8 *)g_executable + 0x3be8d0;
        g_async_continuation = target + sizeof(async_expected);
        result = install_jump(target, async_expected, sizeof(async_expected), FvParticleAsyncBlendHook);
        if (result != 0) return 30 + result;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        g_executable = GetModuleHandleA(NULL);
        g_random_state_only = GetEnvironmentVariableA(
            "FV_PARTICLE_RANDOM_STATE_ONLY", NULL, 0) != 0;
        char path[MAX_PATH];
        if (GetEnvironmentVariableA("FV_PARTICLE_GATE_TRACE_PATH", path,
                                    sizeof(path)) == 0)
            return FALSE;
        g_log = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (g_log == INVALID_HANDLE_VALUE)
            return FALSE;
        HANDLE thread = CreateThread(NULL, 0, install_hook, NULL, 0, NULL);
        if (thread != NULL)
            CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH && g_log != INVALID_HANDLE_VALUE) {
        CloseHandle(g_log);
        g_log = INVALID_HANDLE_VALUE;
    }
    return TRUE;
}

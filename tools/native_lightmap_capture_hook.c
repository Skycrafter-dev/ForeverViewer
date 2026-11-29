#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Capture-only: arm at a producer yield or before its first call. */
typedef void (__attribute__((thiscall)) *RenderLighting)(void *, void **);
static RenderLighting render_lighting;
static HANDLE resume_event;
static FILE *log_file;
static int first = 1;
static unsigned requested_sample;
static unsigned requested_operation;
static unsigned requested_continuation;
static DWORD original_budget;
static int budget_changed;
static int readback;
static int local_capture, last_spot_seen;
static float requested_spot_position[3], last_spot_position[3];
static float mip_probe_point[3];
static char capture_path[MAX_PATH];
static void *owner;
static IDirect3DDevice9 *device;
static IDirect3DSurface9 *accum_surface, *shadow_surface, *staging_surface, *shadow_staging, *final_surface;
static IDirect3DSurface9 *atlas_surfaces[8];
static unsigned atlas_surface_count;
static HRESULT (WINAPI *set_render_target)(IDirect3DDevice9 *, DWORD, IDirect3DSurface9 *);
typedef int (__attribute__((thiscall)) *RenderSample)(void *);
static RenderSample render_sample;
typedef void (__attribute__((thiscall)) *RenderSpotMulti)(void *, void **, const float *);
static RenderSpotMulti render_spot_multi;
typedef int (__attribute__((thiscall)) *CellAreAllMipLow)(void *, void *);
static CellAreAllMipLow cell_are_all_mip_low;
typedef void (__attribute__((thiscall)) *RenderCaster)(void *, void *, void *,
    unsigned, unsigned, void *, void *, void *, void *);
static RenderCaster render_caster;
typedef void (__attribute__((thiscall)) *PackerCreate)(void *, const uint32_t *);
typedef void (__attribute__((thiscall)) *OctreeUpdate)(void *, unsigned, unsigned,
                                                     unsigned, const float *);
static PackerCreate packer_create;
static OctreeUpdate octree_update;
static int init_readback(void);
static int selected_spot(void);

static void snapshot_runtime_code(void) {
    const struct { const char *name; uintptr_t begin, end; } ranges[] = {
        {"IsYieldTimeOut", 0x541400, 0x5414c0},
        {"ComputeSpherePoints_Dir", 0x543500, 0x543970},
        {"RenderAccumSubSample", 0x543b50, 0x543cb0},
        {"RenderAccumEnd", 0x543cb0, 0x543de0},
        {"RenderLightDir", 0x544f60, 0x5452e0},
        {"RenderLightAmbientDome", 0x5457f0, 0x545a40},
        {"RenderLightSpotMulti", 0x545a40, 0x545d60},
        {"CellAreAllMipLow", 0x551eb0, 0x5520b0},
        {"RenderLighting", 0x545d60, 0x546720},
        {"ComputeLighting", 0x546720, 0x546b90},
        {"ZoneVPackerCreate", 0x54fb80, 0x54fdd0},
        {"ChallengeCreateSceneGraph", 0x5fe560, 0x5ff2a0},
        {"ShadowRenderCaster", 0x9ae090, 0x9aed20},
        {"TexRenderGutter", 0x994370, 0x994560},
    };
    for (unsigned i = 0; i < sizeof(ranges) / sizeof(ranges[0]); ++i) {
        char path[MAX_PATH + 80];
        snprintf(path, sizeof(path), "%s.runtime-%s.bin", capture_path, ranges[i].name);
        FILE *file = fopen(path, "wb");
        if (file) {
            fwrite((const void *)ranges[i].begin, ranges[i].end - ranges[i].begin, 1, file);
            fclose(file);
        }
    }
}

static void __attribute__((fastcall)) packer_hook(void *self, void *unused,
                                                 const uint32_t *params) {
    (void)unused;
    fprintf(log_file, "packer-create zone=%p caller=%p levels=%u,%u,%u box=%08x\n",
            self, __builtin_return_address(0), params[0], params[1], params[2], params[8]);
    fflush(log_file);
    packer_create(self, params);
}

static void __attribute__((fastcall)) octree_hook(void *self, void *unused,
        unsigned x, unsigned y, unsigned z, const float *box) {
    (void)unused;
    fprintf(log_file, "octree-update self=%p caller=%p levels=%u,%u,%u box=%p\n",
            self, __builtin_return_address(0), x, y, z, box);
    if (box) fprintf(log_file, "octree-input %.9g %.9g %.9g %.9g %.9g %.9g\n",
            box[0], box[1], box[2], box[3], box[4], box[5]);
    octree_update(self, x, y, z, box);
    const float *grid = (const float *)self + 1;
    fprintf(log_file, "octree-output self=%p %.9g %.9g %.9g %.9g %.9g %.9g\n",
            self, grid[0], grid[1], grid[2], grid[3], grid[4], grid[5]);
    fflush(log_file);
}

static void __attribute__((fastcall)) caster_hook(void *self, void *unused,
        void *zone, void *volume, unsigned mask, unsigned flags,
        void *bounds, void *bitmap, void *planes, void *range) {
    (void)unused;
    if (owner) {
        const uint32_t *producer = owner;
        const uint32_t *packer = *(const uint32_t **)((const char *)zone + 260);
        fprintf(log_file, "caster operation=%u sample=%u volumeFlags=%08x zoneStates=%u,%u viewportPacked=%u\n",
                (producer[31] >> 2) & 7, producer[145],
                ((const uint32_t *)volume)[119], packer[29], packer[30],
                ((const uint32_t *)self)[8]);
        fflush(log_file);
    }
    render_caster(self, zone, volume, mask, flags, bounds, bitmap, planes, range);
}

static HRESULT WINAPI target_hook(IDirect3DDevice9 *self, DWORD index,
                                  IDirect3DSurface9 *surface) {
    const HRESULT result = set_render_target(self, index, surface);
    if (owner && !index && surface && SUCCEEDED(result)) {
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(IDirect3DSurface9_GetDesc(surface, &desc))) {
            IDirect3DSurface9 **slot = NULL;
            if (desc.Format == D3DFMT_G16R16) slot = &accum_surface;
            if (desc.Format == D3DFMT_R32F) slot = &shadow_surface;
            if (desc.Format == D3DFMT_A8R8G8B8 && desc.Width == 8192 && desc.Height == 8192)
                slot = &final_surface;
            if (slot == &final_surface) {
                unsigned i;
                for (i = 0; i < atlas_surface_count; ++i)
                    if (atlas_surfaces[i] == surface) break;
                if (i == atlas_surface_count && i < 8) {
                    IDirect3DSurface9_AddRef(surface);
                    atlas_surfaces[atlas_surface_count++] = surface;
                    fprintf(log_file, "atlas target index=%u surface=%p\n", i, (void *)surface);
                }
            }
            if (slot && *slot != surface) {
                IDirect3DSurface9_AddRef(surface);
                if (*slot) IDirect3DSurface9_Release(*slot);
                *slot = surface;
            }
        }
    }
    return result;
}

static void read_sample(void *self) {
    if (getenv("FV_LIGHTMAP_FINAL_ONLY")) return;
    const uint32_t *words = self;
    const unsigned operation = (words[31] >> 2) & 7;
    const unsigned sample = words[145] - 1;
    D3DSURFACE_DESC desc;
    if (!accum_surface || FAILED(IDirect3DSurface9_GetDesc(accum_surface, &desc))) {
        fprintf(log_file, "readback missing accumulation surface\n");
        return;
    }
    if (!staging_surface) {
        HRESULT result = IDirect3DDevice9_CreateOffscreenPlainSurface(device,
            desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &staging_surface, NULL);
        fprintf(log_file, "readback staging %ux%u format=%u result=%08lx\n",
                desc.Width, desc.Height, desc.Format, (unsigned long)result);
    }
    if (staging_surface) {
        HRESULT result = IDirect3DDevice9_GetRenderTargetData(device, accum_surface,
                                                            staging_surface);
        D3DLOCKED_RECT locked;
        if (SUCCEEDED(result)) {
            result = IDirect3DSurface9_LockRect(staging_surface, &locked, NULL, D3DLOCK_READONLY);
            if (SUCCEEDED(result)) {
                if ((operation == 1 || operation == 2) &&
                        (sample == 0 || sample + 1 == words[144])) {
                    char path[MAX_PATH + 80];
                    snprintf(path, sizeof(path), "%s.op-%u-sample-%u-accum.bin",
                             capture_path, operation, sample);
                    FILE *file = fopen(path, "wb");
                    if (file) {
                        for (unsigned y = 0; y < desc.Height; ++y)
                            fwrite((const char *)locked.pBits + y * locked.Pitch,
                                   desc.Width * 4, 1, file);
                        fclose(file);
                    }
                }
                const unsigned coordinates[][2] = {{100,100},{100,8091},{3000,3000},{3000,5191}};
                for (unsigned i = 0; i < sizeof(coordinates)/sizeof(coordinates[0]); ++i) {
                    const unsigned x = coordinates[i][0], y = coordinates[i][1];
                    if (x >= desc.Width || y >= desc.Height) continue;
                    const uint16_t *pixel = (const uint16_t *)((const char *)locked.pBits +
                        y * locked.Pitch + x * 4);
                    fprintf(log_file, "accum operation=%u sample=%u texel=%u,%u value=%u,%u\n",
                            operation, sample, x, y, pixel[0], pixel[1]);
                }
                IDirect3DSurface9_UnlockRect(staging_surface);
            }
        }
        if (FAILED(result)) fprintf(log_file, "readback failed result=%08lx\n", (unsigned long)result);
    }
    char path[MAX_PATH + 80];
    if (shadow_surface && !shadow_staging) {
        D3DSURFACE_DESC shadow_desc;
        if (SUCCEEDED(IDirect3DSurface9_GetDesc(shadow_surface, &shadow_desc)))
            IDirect3DDevice9_CreateOffscreenPlainSurface(device, shadow_desc.Width,
                shadow_desc.Height, shadow_desc.Format, D3DPOOL_SYSTEMMEM, &shadow_staging, NULL);
    }
    if (shadow_surface && shadow_staging && SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(
            device, shadow_surface, shadow_staging))) {
        D3DLOCKED_RECT locked;
        D3DSURFACE_DESC shadow_desc;
        IDirect3DSurface9_GetDesc(shadow_surface, &shadow_desc);
        if (SUCCEEDED(IDirect3DSurface9_LockRect(shadow_staging, &locked, NULL, D3DLOCK_READONLY))) {
            snprintf(path, sizeof(path), "%s.op-%u-sample-%u-shadow.bin", capture_path, operation, sample);
            FILE *file = fopen(path, "wb");
            if (file) {
                for (unsigned y = 0; y < shadow_desc.Height; ++y)
                    fwrite((const char *)locked.pBits + y * locked.Pitch,
                           shadow_desc.Width * 4, 1, file);
                fclose(file);
            }
            IDirect3DSurface9_UnlockRect(shadow_staging);
        }
    }
    snprintf(path, sizeof(path), "%s.op-%u-sample-%u-constants.bin", capture_path, operation, sample);
    FILE *constants = fopen(path, "wb");
    if (constants) {
        float values[224 * 4];
        if (SUCCEEDED(IDirect3DDevice9_GetPixelShaderConstantF(device, 0, values, 224)))
            fwrite(values, sizeof(values), 1, constants);
        fclose(constants);
    }
    fflush(log_file);
}

static int __attribute__((fastcall)) sample_hook(void *self, void *unused) {
    (void)unused;
    const int result = render_sample(self);
    read_sample(self);
    return result;
}

static void __attribute__((fastcall)) spot_multi_hook(void *self, void *unused,
                                                      void **context, const float *location) {
    (void)unused;
    if (owner) {
        memcpy(last_spot_position, location + 2, sizeof(last_spot_position));
        last_spot_seen = 1;
    }
    render_spot_multi(self, context, location);
    if (first && selected_spot() && getenv("FV_LIGHTMAP_CAPTURE_LOCAL_BEGIN") &&
            *context && *context != (void *)(uintptr_t)0xffffffffu &&
            (((const uint32_t *)*context)[1] == 2681 ||
             ((const uint32_t *)*context)[1] == 2649)) {
        first = 0;
        fprintf(log_file, "ready self=%p local-begin=1 position=%.9g,%.9g,%.9g\n",
                self, last_spot_position[0], last_spot_position[1], last_spot_position[2]);
        fflush(log_file);
        WaitForSingleObject(resume_event, INFINITE);
        /* The original child has initialized and yielded before its next
           actual light draw. F12 records that existing continuation. */
    }
}

static int selected_spot(void) {
    if (!local_capture || !last_spot_seen) return 0;
    for (unsigned i = 0; i < 3; ++i) {
        const float difference = last_spot_position[i] - requested_spot_position[i];
        if (difference < -0.001f || difference > 0.001f) return 0;
    }
    return 1;
}

static int __attribute__((fastcall)) mip_cell_hook(void *self, void *unused, void *cell) {
    (void)unused;
    const int result = cell_are_all_mip_low(self, cell);
    if (owner && selected_spot()) {
        const uint32_t *packer = self, *words = cell;
        const float *cell_values = cell;
        const uint32_t *records = (const uint32_t *)(uintptr_t)words[20];
        const float *plane = (const float *)(uintptr_t)packer[81];
        if (words[19] < 10000 && records && plane) {
            for (unsigned i = 0; i < words[19]; ++i) {
                const uint32_t *record = records + i * 8;
                const float *values = (const float *)record;
                float distance_squared = 0;
                for (unsigned c = 0; c < 3; ++c) {
                    const float delta = values[4+c] - mip_probe_point[c];
                    distance_squared += delta * delta;
                }
                if (distance_squared > values[7] * values[7]) continue;
                const uint32_t *tree = (const uint32_t *)(uintptr_t)record[1];
                const float *packer_values = self;
                fprintf(log_file, "mip cell=%p tree=%p result=%d mode=%u scale=%.9g global=%.9g cellMax=%.9g center=%.9g,%.9g,%.9g radius=%.9g plane=%.9g,%.9g,%.9g,%.9g quality=%u levels=%u",
                        cell, (void *)tree, result, packer[79], packer_values[80],
                        *(const float *)0x00d12c14, cell_values[18], values[4], values[5], values[6],
                        values[7], plane[0], plane[1], plane[2], plane[3], tree[47], tree[43]);
                fprintf(log_file, "\n");
            }
        }
        fflush(log_file);
    }
    return result;
}

static void __attribute__((fastcall)) render_hook(void *self, void *unused,
                                                 void **context) {
    (void)unused;
    if (readback && !device && !init_readback()) {
        fprintf(log_file, "readback initialization failed\n");
        fflush(log_file);
    }
    if (first && getenv("FV_LIGHTMAP_CAPTURE_BEGIN")) {
        first = 0;
        fprintf(log_file, "ready self=%p begin=1\n", self);
        fflush(log_file);
        if (!readback) WaitForSingleObject(resume_event, INFINITE);
        /* F12 arms the next frame. ComputeLighting retains a null child
           context and yields, so defer this whole first call until then. */
        return;
    }
    owner = self;
    last_spot_seen = 0;
    render_lighting(self, context);
    owner = NULL;
    if (*context == (void *)(uintptr_t)0xffffffffu && budget_changed) {
        *(DWORD *)0x00cdc2d4 = original_budget;
        budget_changed = 0;
    }
    if (*context == (void *)(uintptr_t)0xffffffffu && readback) {
        if (accum_surface) IDirect3DSurface9_Release(accum_surface);
        if (shadow_surface) IDirect3DSurface9_Release(shadow_surface);
        if (staging_surface) IDirect3DSurface9_Release(staging_surface);
        if (shadow_staging) IDirect3DSurface9_Release(shadow_staging);
        accum_surface = shadow_surface = staging_surface = shadow_staging = NULL;
        if (final_surface) {
            D3DSURFACE_DESC desc;
            IDirect3DSurface9 *staging = NULL;
            IDirect3DSurface9_GetDesc(final_surface, &desc);
            HRESULT result = IDirect3DDevice9_CreateOffscreenPlainSurface(device,
                desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &staging, NULL);
            if (SUCCEEDED(result)) result = IDirect3DDevice9_GetRenderTargetData(device, final_surface, staging);
            D3DLOCKED_RECT locked;
            if (SUCCEEDED(result)) {
                result = IDirect3DSurface9_LockRect(staging, &locked, NULL, D3DLOCK_READONLY);
                if (SUCCEEDED(result)) {
                    char path[MAX_PATH + 80];
                    snprintf(path, sizeof(path), "%s.final-bgra.bin", capture_path);
                    FILE *file = fopen(path, "wb");
                    if (file) {
                        for (unsigned y = 0; y < desc.Height; ++y)
                            fwrite((const char *)locked.pBits + y * locked.Pitch, desc.Width * 4, 1, file);
                        fclose(file);
                    }
                    IDirect3DSurface9_UnlockRect(staging);
                }
            }
            fprintf(log_file, "final readback size=%u,%u format=%u result=%08lx\n",
                    desc.Width, desc.Height, desc.Format, (unsigned long)result);
            if (staging) IDirect3DSurface9_Release(staging);
            IDirect3DSurface9_Release(final_surface);
            final_surface = NULL;
        }
        for (unsigned i = 0; i < atlas_surface_count; ++i) {
            IDirect3DSurface9 *staging = NULL;
            D3DSURFACE_DESC desc;
            IDirect3DSurface9_GetDesc(atlas_surfaces[i], &desc);
            HRESULT result = IDirect3DDevice9_CreateOffscreenPlainSurface(device,
                desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &staging, NULL);
            if (SUCCEEDED(result)) result = IDirect3DDevice9_GetRenderTargetData(device, atlas_surfaces[i], staging);
            D3DLOCKED_RECT locked;
            if (SUCCEEDED(result)) {
                result = IDirect3DSurface9_LockRect(staging, &locked, NULL, D3DLOCK_READONLY);
                if (SUCCEEDED(result)) {
                    char path[MAX_PATH + 80];
                    snprintf(path, sizeof(path), "%s.atlas-%u-bgra.bin", capture_path, i);
                    FILE *file = fopen(path, "wb");
                    if (file) {
                        for (unsigned y = 0; y < desc.Height; ++y)
                            fwrite((const char *)locked.pBits + y * locked.Pitch, desc.Width * 4, 1, file);
                        fclose(file);
                    }
                    IDirect3DSurface9_UnlockRect(staging);
                }
            }
            fprintf(log_file, "atlas readback index=%u result=%08lx\n", i, (unsigned long)result);
            if (staging) IDirect3DSurface9_Release(staging);
            IDirect3DSurface9_Release(atlas_surfaces[i]);
        }
        atlas_surface_count = 0;
    }
    const uint32_t *words = (const uint32_t *)self;
    fprintf(log_file, "render context=%p count=%u index=%u\n", *context,
            words[144], words[145]);
    fflush(log_file);
    if (local_capture) {
        if (!selected_spot()) return;
        fprintf(log_file, "selected spot position=%.9g,%.9g,%.9g\n",
                last_spot_position[0], last_spot_position[1], last_spot_position[2]);
    }
    if (!first) return;
    if (requested_continuation) {
        if (!*context || *context == (void *)(uintptr_t)0xffffffffu ||
                ((const uint32_t *)*context)[1] != requested_continuation) return;
        fprintf(log_file, "finish continuation=%u\n", requested_continuation);
    } else if ((requested_operation && ((words[31] >> 2) & 7u) != requested_operation) ||
            words[144] <= 1 || words[145] >= words[144] ||
            words[145] < requested_sample) return;
    first = 0;
    const uint32_t *packer = (const uint32_t *)(uintptr_t)words[111];
    const float *grid = (const float *)packer + 1;
    fprintf(log_file, "grid center=%.9g,%.9g,%.9g half=%.9g,%.9g,%.9g\n",
            grid[0], grid[1], grid[2], grid[3], grid[4], grid[5]);
    fprintf(log_file, "inputs packed=%u compute=%u shadowOptions=%u,%u zoneStates=%u,%u samples=%u,%u,%u size=%u,%u "
            "tiles=%u,%u tile=%u,%u\n", words[131], words[196], words[132], words[133],
            packer[29], packer[30], words[127], words[128], words[129], words[138], words[139], words[134],
            words[135], words[136], words[137]);
    for (unsigned kind = 0; kind < 2; ++kind) {
        const uint32_t *buffer = words + 157 + kind * 3;
        const float *points = (const float *)(uintptr_t)buffer[1];
        if (buffer[0] > 10000) continue;
        for (uint32_t i = 0; i < buffer[0]; ++i)
            fprintf(log_file, "sample %s %u %.9g %.9g %.9g\n",
                    kind ? "directional" : "ambient", i,
                    points[3*i], points[3*i+1], points[3*i+2]);
    }
    fprintf(log_file, "ready self=%p\n", self);
    fflush(log_file);
    if (!readback) WaitForSingleObject(resume_event, INFINITE);
}

static void *install(uintptr_t address, const unsigned char *expected,
                     size_t count, void *replacement) {
    unsigned char *source = (unsigned char *)address;
    DWORD protection;
    if (memcmp(source, expected, count)) return NULL;
    unsigned char *trampoline = VirtualAlloc(NULL, count + 5,
        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!trampoline) return NULL;
    memcpy(trampoline, source, count);
    trampoline[count] = 0xe9;
    *(int32_t *)(trampoline + count + 1) =
        (int32_t)(source + count - (trampoline + count + 5));
    if (!VirtualProtect(source, count, PAGE_EXECUTE_READWRITE, &protection))
        return NULL;
    source[0] = 0xe9;
    *(int32_t *)(source + 1) = (int32_t)((unsigned char *)replacement - source - 5);
    memset(source + 5, 0x90, count - 5);
    VirtualProtect(source, count, protection, &protection);
    FlushInstructionCache(GetCurrentProcess(), source, count);
    return trampoline;
}

static int init_readback(void) {
    device = *(IDirect3DDevice9 **)0x00d75a5c;
    if (!device) return 0;
    void **vtable = *(void ***)device;
    DWORD protection;
    const unsigned char sample_bytes[] = {0x83,0xec,0x10,0x53,0x55};
    render_sample = (RenderSample)install(0x00543b50, sample_bytes,
                                          sizeof(sample_bytes), sample_hook);
    if (!render_sample) return 0;
    if (!VirtualProtect(&vtable[37], sizeof(void *), PAGE_EXECUTE_READWRITE, &protection))
        return 0;
    set_render_target = (void *)vtable[37];
    vtable[37] = (void *)target_hook;
    VirtualProtect(&vtable[37], sizeof(void *), protection, &protection);
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        char path[MAX_PATH];
        const unsigned char render_bytes[] = {0x6a,0xff,0x68,0x26,0x61,0xa9,0x00};
        if (!GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_LOG", path, sizeof(path)))
            return FALSE;
        log_file = fopen(path, "w");
        if (!log_file) return FALSE;
        memcpy(capture_path, path, strlen(path) + 1);
        snapshot_runtime_code();
        readback = GetEnvironmentVariableA("FV_LIGHTMAP_READBACK", path, sizeof(path)) != 0;
        if (GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_SAMPLE_KIND", path, sizeof(path))) {
            requested_operation = (unsigned)strtoul(path, NULL, 10);
            if (requested_operation != 1 && requested_operation != 2) return FALSE;
        }
        if (GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_FINISH_STAGE", path, sizeof(path))) {
            /* RenderLighting's existing yield continuations, not extra calls
               or changes to light/sample/texture inputs. */
            if (!strcmp(path, "gutter")) requested_continuation = 2237;
            else if (!strcmp(path, "mips")) requested_continuation = 2252;
            else if (!strcmp(path, "export")) requested_continuation = 2267;
            else return FALSE;
        }
        if (GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_LOCAL_POSITION", path, sizeof(path))) {
            if (sscanf(path, "%f,%f,%f", requested_spot_position,
                       requested_spot_position + 1, requested_spot_position + 2) != 3) return FALSE;
            local_capture = 1;
            const unsigned char spot_bytes[] = {0x83,0xec,0x6c,0x53,0x55};
            render_spot_multi = (RenderSpotMulti)install(0x00545a40, spot_bytes,
                    sizeof(spot_bytes), spot_multi_hook);
            if (!render_spot_multi) return FALSE;
        }
        if (GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_MIP_POINT", path, sizeof(path))) {
            if (!local_capture || sscanf(path, "%f,%f,%f", mip_probe_point,
                       mip_probe_point + 1, mip_probe_point + 2) != 3) return FALSE;
            const unsigned char mip_bytes[] = {0xd9,0xee,0x83,0xec,0x14};
            cell_are_all_mip_low = (CellAreAllMipLow)install(0x00551eb0, mip_bytes,
                    sizeof(mip_bytes), mip_cell_hook);
            if (!cell_are_all_mip_low) return FALSE;
        }
        if (GetEnvironmentVariableA("FV_LIGHTMAP_CAPTURE_SAMPLE", path, sizeof(path))) {
            requested_sample = (unsigned)strtoul(path, NULL, 10);
            original_budget = *(DWORD *)0x00cdc2d4;
            *(DWORD *)0x00cdc2d4 = 0;
            budget_changed = 1;
            fprintf(log_file, "yield budget original=%lu captured=0 target=%u\n",
                    (unsigned long)original_budget, requested_sample);
        }
        resume_event = CreateEventA(NULL, TRUE, FALSE, "ForeverViewerLightMapResume");
        render_lighting = (RenderLighting)install(0x00545d60, render_bytes,
                                                  sizeof(render_bytes), render_hook);
        const unsigned char caster_bytes[] = {0x81,0xec,0xac,0x00,0x00,0x00};
        render_caster = (RenderCaster)install(0x009ae090, caster_bytes,
                                               sizeof(caster_bytes), caster_hook);
        const unsigned char packer_bytes[] = {0x6a,0xff,0x68,0x86,0x6a,0xa9,0x00};
        const unsigned char octree_bytes[] = {0x6a,0xff,0x68,0x48,0x6a,0xa9,0x00};
        packer_create = (PackerCreate)install(0x0054fb80, packer_bytes,
                                                sizeof(packer_bytes), packer_hook);
        octree_update = (OctreeUpdate)install(0x0054f5e0, octree_bytes,
                                               sizeof(octree_bytes), octree_hook);
        fprintf(log_file, "installed render=%p\n", (void *)render_lighting);
        fflush(log_file);
        if (!render_lighting || !render_caster || !packer_create || !octree_update) return FALSE;
    }
    return TRUE;
}

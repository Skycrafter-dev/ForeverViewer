#ifndef FOREVERVIEWER_RENDER_H
#define FOREVERVIEWER_RENDER_H

/*
 * ForeverViewer render module: a stable C interface.
 *
 * Draws TMUF maps and block scenes with ForeverViewer's Vulkan renderer
 * (materials, baked lighting, shadows, water, sky, post effects) for any
 * host: a game, an editor, a TAS tool. It renders only: the host says where
 * the camera and the cars are each frame. No race simulation is needed.
 *
 * Objects are opaque handles:
 *   fvr_context  one Vulkan device and one TMUF installation
 *   fvr_scene    a map or block scene loaded on a context (GPU resident)
 *   fvr_target   an image frames are drawn into (owned, or the host's VkImage)
 *
 * Compatibility rules:
 * - Every struct passed in starts with `uint32_t size`, which the caller
 *   sets to sizeof the struct it was compiled with. The library reads only
 *   that many bytes, so callers built against an older header keep working;
 *   fields it does not receive take their defaults. Zero is the default of
 *   every field unless its comment says otherwise, so `T x = {sizeof x};`
 *   (or FVR_INIT) gives a struct of defaults.
 * - Structs filled by the library (`*_info`, fvr_vulkan_handles,
 *   fvr_vulkan_requirements, fvr_shared_slot_handles) also carry `size`,
 *   set by the caller; the library fills at most that many bytes.
 * - Arrays of structs are read with the first element's `size` as their
 *   stride, so every element of one array has the same size.
 * - New fields are only ever appended. Functions are never changed, only
 *   added. Enumerated values are uint32_t.
 * - Vulkan handles cross the interface as void * (dispatchable: instance,
 *   physical device, device, queue) or uint64_t (non-dispatchable: image,
 *   semaphore), so this header does not need vulkan.h. Vulkan enum and flag
 *   values (VkFormat, VkImageLayout, ...) are passed as uint32_t.
 * - Text is UTF-8. Strings returned by the library stay valid until the
 *   object that returned them is destroyed or the next call that says it
 *   replaces them.
 *
 * Threading: calls on one context and on the scenes and targets made from it
 * must not overlap (the host serialises them). Different contexts are
 * independent. fvr_last_error is per thread.
 *
 * Image orientation: frames keep OpenGL's row order, row 0 at the bottom,
 * in every target. fvr_target_read_pixels returns rows top-down.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(FOREVERVIEWER_RENDER_BUILD_SHARED)
#    define FVR_API __declspec(dllexport)
#  elif defined(FOREVERVIEWER_RENDER_SHARED)
#    define FVR_API __declspec(dllimport)
#  else
#    define FVR_API
#  endif
#elif defined(__GNUC__)
#  define FVR_API __attribute__((visibility("default")))
#else
#  define FVR_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* --- version ------------------------------------------------------------ */

#define FVR_VERSION_MAJOR 0
#define FVR_VERSION_MINOR 3
#define FVR_VERSION_PATCH 0
#define FVR_MAKE_VERSION(major, minor, patch) \
    ((((uint32_t)(major)) << 22) | (((uint32_t)(minor)) << 12) | ((uint32_t)(patch)))
#define FVR_VERSION FVR_MAKE_VERSION(FVR_VERSION_MAJOR, FVR_VERSION_MINOR, FVR_VERSION_PATCH)

/* The library's version (FVR_MAKE_VERSION form). A host built against
 * major M runs with any library of major M and an equal or newer minor.
 * While the major is 0, the minor takes the major's place: a host built
 * against 0.N runs with libraries 0.N.x. */
FVR_API uint32_t fvr_version(void);

/* Whether this library serves a host built against `header_version`
 * (pass FVR_VERSION): the same major and an equal or newer minor, or,
 * while the major is 0, the same minor. The library cannot tell which
 * header a host was built with, so hosts check at startup:
 *   if (!fvr_version_compatible(FVR_VERSION)) { ... refuse to run ... } */
FVR_API int32_t fvr_version_compatible(uint32_t header_version);

/* A struct of defaults: `fvr_view view = FVR_INIT(fvr_view);` */
#ifdef __cplusplus
} /* extern "C" */
template <typename T>
inline T fvr_init_struct() {
    T value{};
    value.size = static_cast<uint32_t>(sizeof(T));
    return value;
}
extern "C" {
#  define FVR_INIT(type) fvr_init_struct<type>()
#else
#  define FVR_INIT(type) ((type){.size = (uint32_t)sizeof(type)})
#endif

/* --- results ------------------------------------------------------------ */

typedef int32_t fvr_result;
#define FVR_OK 0
#define FVR_ERROR_INVALID_ARGUMENT (-1)  /* null handle/pointer, bad size, bad value */
#define FVR_ERROR_UNSUPPORTED (-2)       /* asked for something this build cannot do */
#define FVR_ERROR_INSTALLATION (-3)      /* packs or game data unusable */
#define FVR_ERROR_LOAD (-4)              /* the map or scene could not be built */
#define FVR_ERROR_DEVICE (-5)            /* no usable Vulkan device, device lost; recreate the context */
#define FVR_ERROR_TOO_SMALL (-6)         /* an output buffer is too small */
#define FVR_ERROR_NOT_READY (-7)         /* a shared frame slot the host has not released yet */
#define FVR_ERROR_INTERNAL (-99)

/* What the last failed call on this thread said, or "" after a success.
 * Valid until the thread's next fvr_* call. */
FVR_API const char *fvr_last_error(void);

/* --- handles ------------------------------------------------------------ */

typedef struct fvr_context_t *fvr_context;
typedef struct fvr_scene_t *fvr_scene;
typedef struct fvr_target_t *fvr_target;

/* --- values ------------------------------------------------------------- */

/* Environments and their cars, in TMUF's order. */
#define FVR_ENVIRONMENT_ALPINE 0u
#define FVR_ENVIRONMENT_SPEED 1u
#define FVR_ENVIRONMENT_RALLY 2u
#define FVR_ENVIRONMENT_ISLAND 3u
#define FVR_ENVIRONMENT_COAST 4u
#define FVR_ENVIRONMENT_BAY 5u
#define FVR_ENVIRONMENT_STADIUM 6u

#define FVR_VEHICLE_SNOW_CAR 0u
#define FVR_VEHICLE_DESERT_CAR 1u
#define FVR_VEHICLE_RALLY_CAR 2u
#define FVR_VEHICLE_ISLAND_CAR 3u
#define FVR_VEHICLE_COAST_CAR 4u
#define FVR_VEHICLE_BAY_CAR 5u
#define FVR_VEHICLE_STADIUM_CAR 6u

/* Image formats of targets and readback. */
#define FVR_FORMAT_RGBA8 0u /* VK_FORMAT_R8G8B8A8_UNORM; the default */
#define FVR_FORMAT_BGRA8 1u /* VK_FORMAT_B8G8R8A8_UNORM */
#define FVR_FORMAT_RGB8 2u  /* readback only: 3 bytes per pixel */

/* --- game files ------------------------------------------------------------ */

/* Where game files live, with paths as the game names them, relative to
 * the area ("Stadium\\Media\\Texture\\Image\\Road.dds"); '\\' or '/'
 * separators, any letter case. */
#define FVR_AREA_PACKS 0u     /* packlist.dat and the *.pak archives */
#define FVR_AREA_GAMEDATA 1u  /* loose game files */
#define FVR_AREA_USER 2u      /* the player's folder: profile, skins, mods */
#define FVR_AREA_DOWNLOADS 3u /* files tracks name by URL, by game path */

typedef struct fvr_file_info {
    uint32_t size;      /* of this struct */
    const char *path;   /* relative to the area, '/' separators */
    uint64_t byte_count;
    uint64_t stamp;     /* changes when the file does (for cache keys) */
} fvr_file_info;

/* A host's source of game files. The library calls it from several
 * threads at once, with game paths: match them ignoring letter case and
 * treating '\\' and '/' alike. */
typedef struct fvr_file_provider {
    uint32_t size;
    void *user;
    /* Reads a whole file: hands its bytes to write(sink, ...) (in one call
     * or several, in order) and returns 1, or returns 0 when it is absent
     * or unreadable. */
    int32_t (*read)(void *user, uint32_t area, const char *path, void *sink,
                    void (*write)(void *sink, const void *bytes, size_t count));
    /* Calls add(sink, &info) for every file under `directory`,
     * recursively ("" is the whole area). */
    void (*list)(void *user, uint32_t area, const char *directory, void *sink,
                 void (*add)(void *sink, const fvr_file_info *info));
    /* Fills the file's byte_count and stamp (path may be left NULL; the
     * library sets `size`, write no further); 1 when it exists. */
    int32_t (*stat)(void *user, uint32_t area, const char *path,
                    fvr_file_info *info);
    /* Optional: the file's local disk path (UTF-8); 1 when written. Videos
     * (.bik) only play from a local path, and the packs' folder is found
     * from packlist.dat's. */
    int32_t (*local_path)(void *user, uint32_t area, const char *path,
                          char *buffer, size_t buffer_size);
    /* Optional: the library no longer uses the provider. */
    void (*release)(void *user);
} fvr_file_provider;

/* --- context ------------------------------------------------------------ */

/* A Vulkan device the host created and shares with the library (see
 * fvr_vulkan_requirements for what it must enable). The library submits on
 * the given queue; lock_queue/unlock_queue, when set, surround each of its
 * uses of the queue, so a host that submits from other threads can share
 * it. The device must outlive the context. */
typedef struct fvr_host_vulkan {
    uint32_t size;
    void *instance;        /* VkInstance */
    void *physical_device; /* VkPhysicalDevice */
    void *device;          /* VkDevice */
    uint32_t queue_family;
    uint32_t queue_index;
    void *get_instance_proc_addr; /* PFN_vkGetInstanceProcAddr; optional */
    void (*lock_queue)(void *user);
    void (*unlock_queue)(void *user);
    void *queue_user;
    /* The Vulkan version the host's instance was made for (0: 1.2). */
    uint32_t api_version;
} fvr_host_vulkan;

/* What a host device must enable for the library. */
typedef struct fvr_vulkan_requirements {
    uint32_t size;
    /* In: the Vulkan version of the host's instance (0: 1.2). Out: the
     * version the device must offer. */
    uint32_t api_version;
    const char *const *instance_extensions;
    uint32_t instance_extension_count;
    const char *const *device_extensions;
    uint32_t device_extension_count;
    /* A VkPhysicalDeviceFeatures2 chain to merge into VkDeviceCreateInfo.
     * Library-owned; valid until the next call. */
    const void *features_chain;
} fvr_vulkan_requirements;

/* physical_device may be NULL for the instance-level part only. Fails
 * (FVR_ERROR_UNSUPPORTED) when the device cannot run the renderer. */
FVR_API fvr_result fvr_vulkan_requirements_get(void *physical_device,
                                               fvr_vulkan_requirements *out);

#define FVR_CONTEXT_VALIDATION 0x1u /* enable VK_LAYER_KHRONOS_validation */
/* Frames always draw everything the game draws. This adds the occluder
 * depth pre-pass (same image; faster GPU, slower CPU);
 * FOREVERVIEWER_QUALITY=full does the same as this. */
#define FVR_CONTEXT_FULL_QUALITY 0x2u
/* The device also gets the GPU's video encoder when it has one
 * (fvr_video_encoder_create). Not with host_vulkan. */
#define FVR_CONTEXT_VIDEO_ENCODE 0x4u
/* Shaders never compute in 64-bit floats, even where the GPU can: for
 * drivers whose shader compilers crash on such code. The CPU then computes
 * those values, with the same pictures. */
#define FVR_CONTEXT_NO_FLOAT64 0x8u

/* A window of the host's the module presents to (fvr_target_create_window).
 * It is given at context creation, which makes the device for it. */
#define FVR_WINDOW_XLIB 1u    /* display: Display *, window: Window */
#define FVR_WINDOW_XCB 2u     /* display: xcb_connection_t *, window: xcb_window_t */
#define FVR_WINDOW_WAYLAND 3u /* display: wl_display *, window: (uintptr_t) wl_surface * */
#define FVR_WINDOW_WIN32 4u   /* display: HINSTANCE, window: (uintptr_t) HWND */

typedef struct fvr_window_desc {
    uint32_t size;
    uint32_t platform; /* FVR_WINDOW_* */
    void *display;
    uint64_t window;
} fvr_window_desc;

typedef struct fvr_context_desc {
    uint32_t size;
    uint32_t flags; /* FVR_CONTEXT_* */
    /* An installed TMNF or TMUF: its folder, its Packs folder, or its
     * GameData folder. Required unless `files` supplies everything. */
    const char *packs_directory;
    /* Optional: GameData next to the Packs directory by default. Gives user
     * content (skins) and the light-map size. */
    const char *game_data_directory;
    /* Optional writable directory where baked light maps are kept, so a
     * map loads without its bake (seconds) the next time. */
    const char *cache_directory;
    /* CPU threads for a light-map bake's setup (the bake runs on the GPU);
     * 0: all hardware threads. */
    uint32_t lighting_threads;
    /* With no host device: which physical device, as an index into
     * vkEnumeratePhysicalDevices plus one; 0 picks the first that is not
     * a software rasteriser (FOREVERVIEWER_VULKAN_DEVICE overrides). */
    uint32_t physical_device;
    /* Optional: draw on the host's device instead of creating one. */
    const fvr_host_vulkan *host_vulkan;
    /* Optional: files maps fetch by URL (custom signs, skins, mods),
     * looked up before the installation's. */
    const char *downloads_directory;
    /* Optional: the host's game files, read before the installation's (or
     * instead of one, without packs_directory). Copied; the provider's
     * functions and user must stay valid until its release call. Without
     * an installation, also give game_data_directory when GameData is on
     * disk: the race layer's physics reads a few loose files from it. A
     * missing profile (Config\\Default.SystemConfig.Gbx) renders with the
     * default settings; its bytes are part of light-map cache keys. */
    const fvr_file_provider *files;
    /* Optional: a window to present to (not with host_vulkan). */
    const fvr_window_desc *window;
} fvr_context_desc;

FVR_API fvr_result fvr_context_create(const fvr_context_desc *desc,
                                      fvr_context *context);
/* Waits for the device, then frees every scene and target made from it. */
FVR_API void fvr_context_destroy(fvr_context context);

/* The device the context draws on, so a host can make images on it,
 * share it, or wait on it. */
typedef struct fvr_vulkan_handles {
    uint32_t size;
    void *instance;
    void *physical_device;
    void *device;
    void *queue;
    uint32_t queue_family;
    uint32_t api_version;
    const char *device_name;
    /* Identify the device to OpenGL (GL_EXT_memory_object's
     * GL_DEVICE_UUID_EXT/GL_DRIVER_UUID_EXT) and Direct3D (adapter LUID,
     * when device_luid_valid is 1). */
    uint8_t device_uuid[16];
    uint8_t driver_uuid[16];
    uint8_t device_luid[8];
    uint32_t device_luid_valid;
    /* 1: a CPU implementation (llvmpipe, lavapipe): far slower than a GPU,
     * chosen because no GPU could draw (or asked for). */
    uint32_t software;
} fvr_vulkan_handles;

FVR_API fvr_result fvr_context_get_vulkan(fvr_context context,
                                          fvr_vulkan_handles *handles);

/* Waits until the device finished every frame submitted so far. */
FVR_API fvr_result fvr_context_wait_idle(fvr_context context);

/* Writes what the GPU caches gained (compiled programs, the pipelines made)
 * to the cache directory now; loads write them too. Hosts that never destroy
 * the context call it after the first frames of a map. */
FVR_API fvr_result fvr_context_save_caches(fvr_context context);

/* Adds a file the host holds in memory, in front of every other source,
 * for the loads that follow (not while a load runs). Replaces a file of
 * the same path. The bytes are copied. */
FVR_API fvr_result fvr_context_add_file(fvr_context context, uint32_t area,
                                        const char *path, const void *bytes,
                                        size_t byte_count, uint64_t stamp);

/* --- scenes -------------------------------------------------------------- */

#define FVR_SCENE_NO_DECORATION 0x1u /* blocks only: no stands, terrain, clouds */
/* Block scenes: also build a ghost car (fvr_view.vehicles[1]). Map scenes
 * always have one, as races build maps, so both share light-map caches. */
#define FVR_SCENE_GHOST_CAR 0x2u
/* Return before the light-map bake: frames show a neutral light map, then
 * a coarse bake, then the full one, while the bake runs in the background
 * (fvr_scene_lighting_pending says when it is done). */
#define FVR_SCENE_LIGHTING_IN_BACKGROUND 0x4u
/* Races: detect the car's figures for the race HUD's figure messages, as
 * replays always do (outside Stadium each tick takes about a third longer). */
#define FVR_SCENE_RACE_FIGURE_MESSAGES 0x8u

/* A map: a .Challenge.Gbx file, by path or bytes (bytes win when set). */
typedef struct fvr_map_desc {
    uint32_t size;
    uint32_t flags; /* FVR_SCENE_* */
    const char *path;
    const void *bytes;
    size_t byte_count;
    /* Optional skins of the car and the ghost car: game paths of skin zips
     * in the player's folder or the downloads, as replays name them
     * ("Skins\\Vehicles\\StadiumCar\\Red.zip"); a host can add them with
     * fvr_context_add_file(FVR_AREA_USER, ...). */
    const char *vehicle_skin;
    const char *ghost_skin;
} fvr_map_desc;

/* One block on the environment grid, with the values a Challenge.Gbx
 * archives. World position is (x, y, z) times the block size (32 x 8 x 32
 * metres in Stadium). */
#define FVR_BLOCK_GROUND 0x1u /* the block's terrain-resting form */

typedef struct fvr_block {
    uint32_t size;
    const char *name;
    uint32_t x, y, z;
    uint32_t direction; /* 0-3 */
    uint32_t variant;
    uint32_t flags;     /* FVR_BLOCK_* */
} fvr_block;

/* A scene composed by the host from installed blocks; no map file. */
typedef struct fvr_blocks_desc {
    uint32_t size;
    uint32_t flags; /* FVR_SCENE_* */
    const char *name;     /* identifies the scene in the light-map cache */
    uint32_t environment; /* FVR_ENVIRONMENT_*; default Alpine (0): set it */
    uint32_t vehicle;     /* FVR_VEHICLE_* */
    const char *mood;     /* Sunrise, Day (default), Sunset, Night */
    uint32_t grid[3];     /* grid size; 0: the environment's (32^3 Stadium) */
    const fvr_block *blocks; /* block_count, strided by blocks[0].size */
    uint32_t block_count;
    /* Light-map bake detail: atlas size cap (power of two, 0: the display
     * settings'), and shadow framing scale (0 or 1: the game's). */
    uint32_t light_map_atlas_limit;
    float light_map_shadow_scale;
    /* Optional skins, as fvr_map_desc's. */
    const char *vehicle_skin;
    const char *ghost_skin;
} fvr_blocks_desc;

/* Builds the scene on the CPU, uploads it, and bakes its light map unless
 * cached or shipped with the game. Takes about a second for a Stadium map,
 * plus the bake. */
FVR_API fvr_result fvr_scene_load_map(fvr_context context,
                                      const fvr_map_desc *desc,
                                      fvr_scene *scene);
FVR_API fvr_result fvr_scene_load_blocks(fvr_context context,
                                         const fvr_blocks_desc *desc,
                                         fvr_scene *scene);
FVR_API void fvr_scene_destroy(fvr_scene scene);

/* What a loaded scene is. Strings live as long as the scene. */
typedef struct fvr_scene_info {
    uint32_t size;
    uint32_t environment;
    uint32_t vehicle;
    const char *mood;
    const char *name;   /* with TMUF's formatting codes */
    const char *author;
    const char *uid;
    /* Where the map puts the car at its start (identity for block scenes). */
    float start_position[3];
    float start_rotation[4]; /* quaternion x, y, z, w */
} fvr_scene_info;

FVR_API fvr_result fvr_scene_get_info(fvr_scene scene, fvr_scene_info *info);

/* 1 while the scene's background light-map bake is not shown in full yet,
 * else 0. It only turns 0 when a frame is drawn, so keep rendering. */
FVR_API int32_t fvr_scene_lighting_pending(fvr_scene scene);

/* --- car skins ------------------------------------------------------------ */

/* The car's skin from the next frame on: a skin zip by game path, as
 * fvr_map_desc's vehicle_skin (the player's folder, GameData or the
 * downloads), a zip file on the local disk, or NULL or "" for the car's own
 * material. Only the skin's car image (its Diffuse.dds) applies. */
FVR_API fvr_result fvr_scene_set_vehicle_skin(fvr_scene scene, const char *skin);
/* As fvr_scene_set_vehicle_skin, from a skin zip's bytes (none: the car's
 * own material). */
FVR_API fvr_result fvr_scene_set_vehicle_skin_bytes(fvr_scene scene, const void *zip,
                                                    size_t byte_count);

/* The skin the player's TrackMania profile picks for a car
 * (FVR_VEHICLE_*): its game path, written with a terminating NUL into
 * `buffer` (an empty string when the profile picks none or the game never
 * ran). `length` (optional) receives the path's length; FVR_ERROR_TOO_SMALL
 * when the buffer cannot hold it. */
FVR_API fvr_result fvr_context_profile_vehicle_skin(fvr_context context, uint32_t vehicle,
                                                    char *buffer, size_t buffer_size,
                                                    size_t *length);
/* The skins installed for a car (FVR_VEHICLE_*) in GameData, the player's
 * folder and the downloads: `each` is called with every skin's game path,
 * in order. `count` (optional) receives how many. */
FVR_API fvr_result fvr_context_vehicle_skins(fvr_context context, uint32_t vehicle,
                                             void (*each)(void *user, const char *skin),
                                             void *user, uint32_t *count);

/* --- targets ------------------------------------------------------------- */

/* An image the context owns, for offscreen rendering and readback. */
typedef struct fvr_target_desc {
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t format; /* FVR_FORMAT_RGBA8 or FVR_FORMAT_BGRA8 */
} fvr_target_desc;

/* A VkImage the host made on the context's device. 2D, one level, one
 * layer, single-sampled, R8G8B8A8_UNORM or B8G8R8A8_UNORM, created with
 * COLOR_ATTACHMENT | SAMPLED | TRANSFER_SRC | TRANSFER_DST usage. Frames
 * draw straight into it (no copy). It must outlive the target. */
typedef struct fvr_vulkan_image_desc {
    uint32_t size;
    uint64_t image;  /* VkImage */
    uint32_t format; /* VkFormat */
    uint32_t width;
    uint32_t height;
    uint32_t usage;  /* VkImageUsageFlags it was created with */
    /* VkImageLayout the image is in when each frame starts (UNDEFINED:
     * contents may be discarded), and the layout frames leave it in
     * (UNDEFINED: COLOR_ATTACHMENT_OPTIMAL). */
    uint32_t layout_before;
    uint32_t layout_after;
} fvr_vulkan_image_desc;

FVR_API fvr_result fvr_target_create(fvr_context context,
                                     const fvr_target_desc *desc,
                                     fvr_target *target);
FVR_API fvr_result fvr_target_wrap_vulkan(fvr_context context,
                                          const fvr_vulkan_image_desc *desc,
                                          fvr_target *target);
/* Waits for frames still drawing into it. */
FVR_API void fvr_target_destroy(fvr_target target);

/* The target's VkImage (owned or wrapped), for hosts that sample or copy
 * it on the context's device after fvr_render. */
FVR_API uint64_t fvr_target_vulkan_image(fvr_target target);

/* Copies the last frame drawn into the target to memory (not for shared
 * targets, which the host reads itself), top-down rows of
 * `format` (RGBA8, BGRA8, or RGB8) with `row_bytes` between rows (0:
 * tightly packed). Waits for the frame. Needs width * height pixels of
 * room; FVR_ERROR_TOO_SMALL otherwise. */
FVR_API fvr_result fvr_target_read_pixels(fvr_target target, uint32_t format,
                                          void *pixels, size_t pixels_size,
                                          size_t row_bytes);

/* --- video encoding (FVR_CONTEXT_VIDEO_ENCODE) ---------------------------
 * The GPU's own video encoder encodes the frames drawn into a target as
 * AV1, without copying them to memory. Packets are AV1 temporal units
 * without temporal delimiters, the sequence header in front of each key
 * frame's: an MP4 (av01) sample each. */
typedef struct fvr_video_encoder_t *fvr_video_encoder;

#define FVR_VIDEO_AV1 1u

typedef struct fvr_video_encoder_desc {
    uint32_t size;
    uint32_t codec; /* FVR_VIDEO_AV1 */
    uint32_t width; /* even; the target's */
    uint32_t height;
    uint32_t frames_per_second;
    uint32_t key_interval; /* frames between key frames; 0: 5 seconds */
    uint32_t quality;      /* 1 (smallest) to 100 (finest); 0: the default */
} fvr_video_encoder_desc;

typedef struct fvr_video_packet {
    uint32_t size;
    const uint8_t *bytes; /* valid until the next call on the encoder */
    size_t byte_count;
    uint32_t key;
    uint64_t frame;
} fvr_video_packet;

/* FVR_ERROR_UNSUPPORTED (fvr_last_error says why) when the GPU, its driver
 * or the context's device cannot encode these settings. */
FVR_API fvr_result fvr_video_encoder_create(fvr_context context, const fvr_video_encoder_desc *desc,
                                            fvr_video_encoder *out);
FVR_API void fvr_video_encoder_destroy(fvr_video_encoder encoder);
/* The AV1 sequence header OBU (for an MP4's av1C). */
FVR_API fvr_result fvr_video_encoder_sequence_header(fvr_video_encoder encoder, const uint8_t **bytes,
                                                     size_t *byte_count);
/* Queues the target's last frame (not a shared target's). */
FVR_API fvr_result fvr_video_encoder_encode(fvr_video_encoder encoder, fvr_target target);
/* Waits for every queued frame. */
FVR_API fvr_result fvr_video_encoder_finish(fvr_video_encoder encoder);
/* The next encoded frame, in order: FVR_OK with a packet, or
 * FVR_ERROR_NOT_READY when none is ready yet. */
FVR_API fvr_result fvr_video_encoder_next(fvr_video_encoder encoder, fvr_video_packet *packet);

/* --- the context's window ---------------------------------------------------- */

#define FVR_PRESENT_NO_VSYNC 0x1u /* present as fast as frames come */

typedef struct fvr_window_target_desc {
    uint32_t size;
    uint32_t flags;  /* FVR_PRESENT_* */
    uint32_t width;  /* the window's size in pixels */
    uint32_t height;
} fvr_window_target_desc;

/* Frames drawn into this target are shown in the context's window
 * (fvr_context_desc.window), upright; fvr_render then also presents.
 * One per context. */
FVR_API fvr_result fvr_target_create_window(fvr_context context,
                                            const fvr_window_target_desc *desc,
                                            fvr_target *target);
/* After the window changed size. */
FVR_API fvr_result fvr_target_resize(fvr_target target, uint32_t width, uint32_t height);

/* --- shared frames ---------------------------------------------------------- */

/* A ring of images on exported memory, for hosts on another API (OpenGL
 * with GL_EXT_memory_object/GL_EXT_semaphore) or in another process. Each
 * slot has an image, a semaphore the frame signals when it is drawn
 * (ready) and one the host signals when it no longer reads it (released);
 * both binary. Per frame:
 *   fvr_render(scene, shared_target, ...);       draws into the next slot
 *   fvr_target_last_slot(shared_target, &slot);
 *   host: wait ready[slot], use image[slot], signal released[slot], flush,
 *         fvr_target_release_slot(shared_target, slot).
 * Rows stay in OpenGL order, so a GL host samples them upright. */
#define FVR_HANDLE_OPAQUE_FD 1u    /* POSIX fds (Linux) */
#define FVR_HANDLE_OPAQUE_WIN32 2u /* NT handles (Windows) */
#define FVR_HANDLE_OPAQUE_WIN32_KMT 5u /* global (KMT) handles (Windows): not closed by the host; some NVIDIA
                                        * drivers' OpenGL imports only these */

typedef struct fvr_shared_target_desc {
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t format;      /* FVR_FORMAT_RGBA8 or FVR_FORMAT_BGRA8 */
    uint32_t slot_count;  /* 0: 2 */
    uint32_t handle_type; /* FVR_HANDLE_*; 0: the platform's */
    /* VkImageLayout the host reads the image in; 0: SHADER_READ_ONLY_OPTIMAL. */
    uint32_t host_layout;
} fvr_shared_target_desc;

/* A slot's handles. Each call makes new handles the caller owns (an fd is
 * consumed by GL's import; NT handles are closed by the caller). */
typedef struct fvr_shared_slot_handles {
    uint32_t size;
    int32_t memory_fd;      /* -1 when not an fd */
    void *memory_win32;
    uint64_t memory_size;   /* for glImportMemory*EXT */
    uint32_t dedicated;     /* always 1: GL_DEDICATED_MEMORY_OBJECT_EXT */
    uint32_t tiling_optimal; /* always 1: GL_OPTIMAL_TILING_EXT */
    int32_t ready_fd;
    void *ready_win32;
    int32_t released_fd;
    void *released_win32;
} fvr_shared_slot_handles;

FVR_API fvr_result fvr_target_create_shared(fvr_context context,
                                            const fvr_shared_target_desc *desc,
                                            fvr_target *target);
FVR_API uint32_t fvr_target_slot_count(fvr_target target);
FVR_API fvr_result fvr_target_export_shared(fvr_target target, uint32_t slot,
                                            fvr_shared_slot_handles *handles);
/* --- Checking a host's import of shared frames -------------------------
 * The GPUs Vulkan offers here, and on one of them a single exported frame
 * of one colour, so that a host can check it reads exactly what this
 * library writes before drawing with that GPU (a PC with several GPUs can
 * import memory from the wrong one without any error). */
typedef struct fvr_gpu_info {
    uint32_t size;
    char name[256];
    uint8_t device_uuid[16];
    uint8_t driver_uuid[16];
    uint8_t device_luid[8];
    uint32_t device_luid_valid;
    uint32_t device_node_mask;
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t driver_version;
    /* 1: a CPU implementation. */
    uint32_t software;
} fvr_gpu_info;
/* The physical devices, numbered 1..count as fvr_context_desc::physical_device. */
FVR_API uint32_t fvr_gpu_count(void);
FVR_API fvr_result fvr_gpu_get_info(uint32_t physical_device, fvr_gpu_info *info);

typedef struct fvr_share_test_t *fvr_share_test;
typedef struct fvr_share_test_desc {
    uint32_t size;
    uint32_t physical_device; /* 1..fvr_gpu_count() */
    uint32_t width;
    uint32_t height;
    uint8_t rgba[4];
    uint32_t handle_type;     /* as fvr_shared_target_desc's */
} fvr_share_test_desc;
/* Makes one frame as fvr_target_create_shared makes them (R8G8B8A8, the
 * native handle type), fills it with rgba by drawing (a cleared colour
 * attachment), hands it to the host in shader-read layout and signals its
 * ready semaphore; returns once the GPU is done. The handles are the
 * caller's, as fvr_target_export_shared's (released is not waited on). */
FVR_API fvr_result fvr_share_test_create(const fvr_share_test_desc *desc, fvr_share_test *out,
                                         fvr_shared_slot_handles *handles);
FVR_API void fvr_share_test_destroy(fvr_share_test test);

/* The slot the last frame drew into. */
FVR_API fvr_result fvr_target_last_slot(fvr_target target, uint32_t *slot);
/* The host flushed its signal of the slot's released semaphore; the slot
 * may be drawn again. fvr_render returns FVR_ERROR_NOT_READY when the next
 * slot is still the host's. */
FVR_API fvr_result fvr_target_release_slot(fvr_target target, uint32_t slot);

/* --- Direct3D textures ------------------------------------------------------ */

/* Textures a D3D11 or D3D12 host made shareable, ordered by one shared
 * fence (ID3D12Fence, or ID3D11Fence on D3D11.4). The host picks the
 * texture (one target per texture) and the fence values: fvr_render on a
 * target waits until the fence reaches fvr_submit.wait_value (the value the
 * host signals after its last use of that texture; 0: none) and signals
 * fvr_submit.signal_value (required; greater than wait_value and than
 * every value signalled before) when the frame is drawn. Leave the
 * submit's semaphores 0. Images reach the host in the GENERAL layout, rows
 * bottom-up (a D3D host flips v). The device must be the host's adapter
 * (compare fvr_vulkan_handles.device_luid). Windows only. */
#define FVR_HANDLE_D3D11_TEXTURE 3u  /* an ID3D11Texture2D's shared NT handle */
#define FVR_HANDLE_D3D12_RESOURCE 4u /* an ID3D12Resource's shared NT handle */

typedef struct fvr_d3d_import_desc {
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t format;      /* FVR_FORMAT_RGBA8 or FVR_FORMAT_BGRA8 */
    uint32_t handle_type; /* FVR_HANDLE_D3D11_TEXTURE or FVR_HANDLE_D3D12_RESOURCE */
    void *const *textures; /* NT handles; they stay the caller's */
    /* D3D12: each resource's allocation size (GetResourceAllocationInfo);
     * NULL for D3D11. */
    const uint64_t *allocation_sizes;
    uint32_t texture_count;
    void *fence;          /* the shared fence's NT handle; stays the caller's */
} fvr_d3d_import_desc;

/* Makes texture_count targets, one per texture, in `targets`. */
FVR_API fvr_result fvr_target_import_d3d(fvr_context context,
                                         const fvr_d3d_import_desc *desc,
                                         fvr_target *targets);

/* --- per-frame view -------------------------------------------------------- */

typedef struct fvr_camera {
    uint32_t size;
    float position[3];
    float target[3];        /* a point it looks at */
    float up[3];            /* 0,0,0: +Y */
    float vertical_fov_degrees; /* 0: 60 */
    float near_clip;        /* 0: 0.2 m */
    float far_clip;         /* 0: 50 km */
} fvr_camera;

#define FVR_VEHICLE_HIDDEN 0x1u
/* The wheel_* fields apply; without it the wheels rest as the scene's car
 * does (on the ground, suspension at rest, not spinning). */
#define FVR_VEHICLE_WHEEL_STATE 0x2u

/* A car as the host wants it shown. All values are presentation: nothing is
 * simulated. Wheels are front left, front right, rear left, rear right. */
typedef struct fvr_vehicle {
    uint32_t size;
    uint32_t flags; /* FVR_VEHICLE_* */
    float position[3];
    float rotation[4];  /* quaternion x, y, z, w; 0,0,0,0: identity */
    float velocity[3];  /* world m/s */
    float steer;        /* -1 (left) to 1 (right) */
    float gas;          /* 0 to 1 */
    float brake;        /* 0 to 1: brake lights */
    float wheel_spin[4];        /* wheel rotation angles, radians */
    float wheel_suspension[4];  /* wheel offsets along the car's up, metres */
    uint32_t wheel_contact;     /* bit i: wheel i touches the ground */
    uint32_t wheel_sliding;     /* bit i: wheel i slides */
    float turbo;        /* 0 to 1 */
    /* Speed along and across the car's heading, m/s: drives smoke, dust
     * and skid emitters (0: taken from velocity). */
    float forward_speed;
    float side_speed;
    float dirt;         /* 0 to 1: dirt on the body */
    /* With FVR_VEHICLE_WHEEL_STATE: each wheel's steering angle about the
     * car's up axis (radians, the simulation's own angle: negative to the
     * left, as TMUF's steer input), where it touches the
     * ground (world), and the TMUF surface it touches (a material id from
     * the physics, FVR_SURFACE_NONE without contact). Skid marks and
     * particles follow these. */
    float wheel_steer[4];
    float wheel_ground_point[4][3];
    uint32_t wheel_surface[4];
} fvr_vehicle;

#define FVR_SURFACE_NONE 0xffffu

typedef struct fvr_view {
    uint32_t size;
    const fvr_camera *camera; /* required */
    /* The host's scene clock in seconds; animates materials, water, clouds
     * and flares. It should increase from frame to frame. */
    double time_seconds;
    /* The scene's car first, then the ghost car of a scene loaded with
     * FVR_SCENE_GHOST_CAR (pose and brake lights only). Without vehicles no
     * car is drawn. Further vehicles are not drawn yet. */
    /* An array of vehicle_count structs, each `vehicles[0].size` bytes. */
    const fvr_vehicle *vehicles;
    uint32_t vehicle_count;
    uint32_t flags; /* FVR_VIEW_* */
} fvr_view;

/* The cars jumped (a rewind, a restart, a teleport): their effects (skid
 * marks, particles, flares) start afresh instead of sweeping across. */
#define FVR_VIEW_RESET_EFFECTS 0x1u

/* Synchronisation with a host's own submissions (all optional): the
 * frame's first submission waits on wait_semaphore, its last signals
 * signal_semaphore. A value of 0 means a binary semaphore, otherwise the
 * timeline value to wait for or signal. */
typedef struct fvr_submit {
    uint32_t size;
    uint64_t wait_semaphore; /* VkSemaphore the frame waits on */
    uint64_t wait_value;
    uint32_t wait_stage;     /* VkPipelineStageFlags; 0: all commands */
    uint64_t signal_semaphore; /* VkSemaphore signalled when it is drawn */
    uint64_t signal_value;
} fvr_submit;

/* Draws one frame of the scene into the target and submits it. Returns
 * once it is submitted; fvr_target_read_pixels, fvr_context_wait_idle or
 * the signal semaphore tell when it is drawn. submit may be NULL. */
FVR_API fvr_result fvr_render(fvr_scene scene, fvr_target target,
                              const fvr_view *view, const fvr_submit *submit);

/* --- flat map ----------------------------------------------------------- */

/* A map's world as plain coloured triangles, for a host that draws a
 * simplified view itself. Each triangle carries its face's normal and its
 * material's colour: the average of the material's main colour texture
 * (weighted by the texels' coverage for see-through materials; alpha is
 * that coverage), times the mesh's vertex colours. Loads on the CPU alone:
 * no context, no GPU. Left out: the car, the sky, LODs other than the
 * nearest, additive glows and what the game does not draw by default. */
typedef struct fvr_flat_vertex {
    float position[3];
    float normal[3];
    uint8_t color[4]; /* r, g, b, a */
} fvr_flat_vertex;

typedef struct fvr_flat_map_desc {
    uint32_t size;
    uint32_t flags; /* none yet */
    /* As fvr_context_desc's. */
    const char *packs_directory;
    const char *game_data_directory;
    /* A Challenge.Gbx or a replay (its map): its path, or its bytes. */
    const char *path;
    const void *bytes;
    size_t byte_count;
} fvr_flat_map_desc;

/* The mesh's colours are see-through (alpha below 255): draw it blended,
 * after the opaque ones. */
#define FVR_FLAT_MESH_TRANSLUCENT 0x1u
/* The mesh's materials show both sides of each triangle (the game culls
 * no face of them); otherwise only the side a triangle's normal points to
 * shows (its vertices turn counter-clockwise seen from there). */
#define FVR_FLAT_MESH_DOUBLE_SIDED 0x2u

typedef struct fvr_flat_mesh {
    uint32_t size;
    uint32_t flags; /* FVR_FLAT_MESH_* */
    /* Three a triangle; valid until fvr_flat_map_destroy. */
    const fvr_flat_vertex *vertices;
    uint32_t vertex_count;
} fvr_flat_mesh;

typedef struct fvr_flat_map_t *fvr_flat_map;

FVR_API fvr_result fvr_flat_map_create(const fvr_flat_map_desc *desc, fvr_flat_map *out);
FVR_API uint32_t fvr_flat_map_mesh_count(fvr_flat_map map);
FVR_API fvr_result fvr_flat_map_get_mesh(fvr_flat_map map, uint32_t index, fvr_flat_mesh *out);
FVR_API void fvr_flat_map_destroy(fvr_flat_map map);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* FOREVERVIEWER_RENDER_H */

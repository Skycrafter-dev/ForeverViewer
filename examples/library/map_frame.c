/*
 * Loads a map and saves one frame of it as a PPM image, through the C
 * interface alone (include/foreverviewer/render.h).
 *
 *   foreverviewer-example-map-frame --packs DIR [--game-data DIR]
 *       [--cache DIR] [--size WxH] MAP.Challenge.Gbx OUT.ppm
 *
 * The car stands at the map's start; the camera looks at it from behind.
 */

#include <foreverviewer/render.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char *what) {
    fprintf(stderr, "%s: %s\n", what, fvr_last_error());
    return 1;
}

/* The direction a rotation (quaternion x, y, z, w) turns +Z to: the car's
 * heading. */
static void forward_of(const float q[4], float out[3]) {
    out[0] = 2.0f * (q[0] * q[2] + q[3] * q[1]);
    out[1] = 2.0f * (q[1] * q[2] - q[3] * q[0]);
    out[2] = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
}

static int write_ppm(const char *path, const unsigned char *rgb, uint32_t width, uint32_t height) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 0;
    fprintf(file, "P6\n%u %u\n255\n", (unsigned)width, (unsigned)height);
    const size_t bytes = (size_t)width * height * 3u;
    const int ok = fwrite(rgb, 1u, bytes, file) == bytes;
    return fclose(file) == 0 && ok;
}

int main(int argc, char **argv) {
    const char *packs = NULL, *game_data = NULL, *cache = NULL, *map_path = NULL, *out_path = NULL;
    unsigned width = 1280u, height = 720u;
    for (int i = 1; i < argc; ++i) {
        const int has_value = i + 1 < argc;
        if (strcmp(argv[i], "--packs") == 0 && has_value) packs = argv[++i];
        else if (strcmp(argv[i], "--game-data") == 0 && has_value) game_data = argv[++i];
        else if (strcmp(argv[i], "--cache") == 0 && has_value) cache = argv[++i];
        else if (strcmp(argv[i], "--size") == 0 && has_value) {
            if (sscanf(argv[++i], "%ux%u", &width, &height) != 2) width = height = 0u;
        } else if (map_path == NULL) map_path = argv[i];
        else if (out_path == NULL) out_path = argv[i];
        else map_path = NULL;
    }
    if (packs == NULL || map_path == NULL || out_path == NULL || width == 0u || height == 0u) {
        fprintf(stderr,
                "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--size WxH] "
                "MAP.Challenge.Gbx OUT.ppm\n",
                argv[0]);
        return 2;
    }

    /* One Vulkan device and one game installation. */
    fvr_context_desc context_desc = FVR_INIT(fvr_context_desc);
    context_desc.packs_directory = packs;
    context_desc.game_data_directory = game_data;
    context_desc.cache_directory = cache; /* baked light maps are kept here */
    /* Frames leave out water reflections and far shadows unless asked:
     * FVR_CONTEXT_FULL_QUALITY draws everything the game draws. */
    context_desc.flags = 0u;
    fvr_context context = NULL;
    if (fvr_context_create(&context_desc, &context) != FVR_OK) return fail("context");

    fvr_vulkan_handles device = FVR_INIT(fvr_vulkan_handles);
    fvr_context_get_vulkan(context, &device);
    const uint32_t version = fvr_version();
    printf("library %u.%u.%u on %s\n", (unsigned)(version >> 22), (unsigned)((version >> 12) & 0x3ffu),
           (unsigned)(version & 0xfffu), device.device_name);

    /* The map: built from the installation, uploaded, its light map baked
     * unless the cache (or the game's own cache) has it. */
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.path = map_path;
    fvr_scene scene = NULL;
    if (fvr_scene_load_map(context, &map, &scene) != FVR_OK) {
        fail("map");
        fvr_context_destroy(context);
        return 1;
    }
    fvr_scene_info info = FVR_INIT(fvr_scene_info);
    fvr_scene_get_info(scene, &info);
    printf("map \"%s\" by %s, mood %s\n", info.name, info.author, info.mood);

    /* An image of the context's own to draw into and read back. */
    fvr_target_desc target_desc = FVR_INIT(fvr_target_desc);
    target_desc.width = width;
    target_desc.height = height;
    fvr_target target = NULL;
    if (fvr_target_create(context, &target_desc, &target) != FVR_OK) {
        fail("target");
        fvr_context_destroy(context);
        return 1;
    }

    /* The car at the start, the camera 7 m behind it and 2.5 m up. */
    fvr_vehicle car = FVR_INIT(fvr_vehicle);
    memcpy(car.position, info.start_position, sizeof car.position);
    memcpy(car.rotation, info.start_rotation, sizeof car.rotation);
    float forward[3];
    forward_of(info.start_rotation, forward);

    fvr_camera camera = FVR_INIT(fvr_camera);
    for (int axis = 0; axis < 3; ++axis) {
        camera.position[axis] = info.start_position[axis] - 7.0f * forward[axis];
        camera.target[axis] = info.start_position[axis] + 4.0f * forward[axis];
    }
    camera.position[1] += 2.5f;
    /* 5 cm to the side: exactly on a block's mid-plane, faces lying in that
       plane are seen edge-on and show as a one-pixel line. */
    camera.position[0] += 0.05f * forward[2];
    camera.position[2] -= 0.05f * forward[0];
    camera.target[0] += 0.05f * forward[2];
    camera.target[2] -= 0.05f * forward[0];
    camera.vertical_fov_degrees = 70.0f;
    fvr_view view = FVR_INIT(fvr_view);
    view.camera = &camera;
    view.time_seconds = 1.0;
    view.vehicles = &car;
    view.vehicle_count = 1u;

    unsigned char *rgb = malloc((size_t)width * height * 3u);
    int status = 0;
    if (rgb == NULL) {
        fprintf(stderr, "out of memory\n");
        status = 1;
    } else if (fvr_render(scene, target, &view, NULL) != FVR_OK) {
        status = fail("render");
    } else if (fvr_target_read_pixels(target, FVR_FORMAT_RGB8, rgb, (size_t)width * height * 3u, 0u) !=
               FVR_OK) {
        status = fail("read pixels");
    } else if (!write_ppm(out_path, rgb, width, height)) {
        fprintf(stderr, "cannot write %s\n", out_path);
        status = 1;
    } else {
        printf("wrote %s (%ux%u)\n", out_path, width, height);
    }
    free(rgb);

    /* Destroying the context frees its scenes and targets too. */
    fvr_context_destroy(context);
    return status;
}

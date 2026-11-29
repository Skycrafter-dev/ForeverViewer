/* Built by package_check.cmake with cc and pkg-config against an installed
 * ForeverViewer, as C99: the header compiles, the shared library links
 * from C and loads. No packs: a context must fail cleanly. With
 * FV_PACKAGE_RACE (foreverviewer-race) the race calls link too. */

#include <foreverviewer/render.h>
#ifdef FV_PACKAGE_RACE
#include <foreverviewer/render_race.h>
#endif

#include <stdio.h>

int main(void) {
    const uint32_t version = fvr_version();
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    fvr_context context = NULL;
    fvr_result result;
    const char *error;
    int ok = 1;

    printf("fvr_version %u.%u.%u\n", (unsigned)(version >> 22), (unsigned)((version >> 12) & 0x3ffu),
           (unsigned)(version & 0xfffu));
    if (version >> 22 != FVR_VERSION_MAJOR || ((version >> 12) & 0x3ffu) < FVR_VERSION_MINOR) {
        printf("library version does not match the header (%u.%u)\n", (unsigned)FVR_VERSION_MAJOR,
               (unsigned)FVR_VERSION_MINOR);
        ok = 0;
    }

    result = fvr_context_create(&desc, &context);
    error = fvr_last_error();
    printf("create without packs: %d (%s)\n", (int)result, error ? error : "");
    if (result != FVR_ERROR_INVALID_ARGUMENT || context != NULL || error == NULL || *error == '\0') ok = 0;

#ifdef FV_PACKAGE_RACE
    {
        fvr_race race = NULL;
        result = fvr_race_create(NULL, NULL, &race);
        printf("race without context: %d\n", (int)result);
        if (result != FVR_ERROR_INVALID_ARGUMENT || race != NULL) ok = 0;
    }
#endif

    if (context != NULL) fvr_context_destroy(context);
    printf("%s\n", ok ? "package ok" : "package FAILED");
    return ok ? 0 : 1;
}

/* The C render API compiles as C99 and links from a C program (built with
 * the render API test). It renders nothing: it checks the header and the
 * symbols. */

#include <foreverviewer/render.h>
#include <foreverviewer/render_race.h>

#include <stdio.h>

int main(void) {
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    fvr_context context = NULL;
    fvr_view view = FVR_INIT(fvr_view);
    fvr_race_view race = FVR_INIT(fvr_race_view);
    /* While the major is 0, only the same minor: 0.3 hosts, not 0.2's. */
    if (!fvr_version_compatible(FVR_VERSION) || !fvr_version_compatible(FVR_MAKE_VERSION(0, 3, 7)) ||
        fvr_version_compatible(FVR_MAKE_VERSION(0, 2, 0)) || fvr_version_compatible(FVR_MAKE_VERSION(0, 4, 0))) {
        printf("version check wrong\n");
        return 1;
    }
    /* No packs: the call must fail cleanly with a message. */
    const fvr_result result = fvr_context_create(&desc, &context);
    printf("fvr %u.%u: create without packs: %d (%s); view %u bytes, race view %u bytes\n",
           (unsigned)(fvr_version() >> 22), (unsigned)((fvr_version() >> 12) & 0x3ffu), (int)result,
           fvr_last_error(), (unsigned)view.size, (unsigned)race.size);
    return result == FVR_ERROR_INVALID_ARGUMENT && context == NULL ? 0 : 1;
}

#ifndef FOREVERVIEWER_RENDER_RACE_H
#define FOREVERVIEWER_RENDER_RACE_H

/*
 * Optional race layer over the C render API (render.h): TMUF's physics
 * drives the car tick by tick from the host's controls, and frames show it
 * as the game does (its car with wheels, suspension, skid marks, smoke and
 * splashes from the simulation, race cameras, countdown, HUD).
 *
 * It lives in the race library (foreverviewer_race), which carries the
 * simulation; render-only hosts link foreverviewer_render and never need
 * this header. Conventions are render.h's: size-first structs, zero means
 * default, fvr_last_error, calls on one context must not overlap.
 */

#include <foreverviewer/render.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fvr_race_t *fvr_race;
typedef struct fvr_snapshot_t *fvr_snapshot;

/* The controls a TMUF player has. Switches are 1 (pressed) or 0; STEER and
 * GAS are analog, -65536 to 65536. */
#define FVR_CONTROL_ACCELERATE 0u
#define FVR_CONTROL_BRAKE 1u
#define FVR_CONTROL_STEER_LEFT 2u
#define FVR_CONTROL_STEER_RIGHT 3u
#define FVR_CONTROL_STEER 4u
#define FVR_CONTROL_GAS 5u
#define FVR_CONTROL_RESPAWN 6u

typedef struct fvr_control_event {
    uint32_t size;
    int32_t time_ms;  /* race time, a multiple of the 10 ms tick */
    uint32_t control; /* FVR_CONTROL_* */
    int32_t value;
} fvr_control_event;

/* Loads a Challenge.Gbx to drive: the scene is built and uploaded (and its
 * light map baked unless cached) on the context, and the race stands at
 * race time 0 with no control held. Of the map desc's flags only
 * FVR_SCENE_LIGHTING_IN_BACKGROUND and FVR_SCENE_RACE_FIGURE_MESSAGES apply;
 * its vehicle_skin dresses the race's car (ghost_skin is unused). */
FVR_API fvr_result fvr_race_create(fvr_context context, const fvr_map_desc *map,
                                   fvr_race *race);
FVR_API void fvr_race_destroy(fvr_race race);
/* The race's car skin from the next frame on, as fvr_scene_set_vehicle_skin
 * takes it (a game path, a zip on disk, or NULL for the car's own material). */
FVR_API fvr_result fvr_race_set_vehicle_skin(fvr_race race, const char *skin);
/* As fvr_race_set_vehicle_skin, from a skin zip's bytes. */
FVR_API fvr_result fvr_race_set_vehicle_skin_bytes(fvr_race race, const void *zip, size_t byte_count);
/* As fvr_scene_lighting_pending, for the race's scene. */
FVR_API int32_t fvr_race_lighting_pending(fvr_race race);

/* Replaces the whole control timeline. */
FVR_API fvr_result fvr_race_set_controls(fvr_race race,
                                         const fvr_control_event *events,
                                         uint32_t count);
/* Advances by `ticks` 10 ms ticks. */
FVR_API fvr_result fvr_race_step(fvr_race race, uint32_t ticks);

#define FVR_WHEEL_FRONT_LEFT 0x1u
#define FVR_WHEEL_FRONT_RIGHT 0x2u
#define FVR_WHEEL_REAR_LEFT 0x4u
#define FVR_WHEEL_REAR_RIGHT 0x8u

typedef struct fvr_race_state {
    uint32_t size;
    uint32_t time_ms;
    float position[3];
    float rotation[4]; /* x, y, z, w */
    float velocity[3];
    float forward_speed;
    float side_speed;
    float steer, gas, brake;
    uint32_t wheel_contact; /* FVR_WHEEL_* bits */
    uint32_t wheel_sliding;
    uint32_t checkpoints;
    uint32_t checkpoints_total;
    uint32_t laps_completed;
    uint32_t laps;
    uint32_t respawns;
    uint32_t finished;
    /* TMUF's precise finish time, within the finishing tick; replays
     * record it rounded down to 10 ms. */
    uint32_t finish_time_ms;
} fvr_race_state;

FVR_API fvr_result fvr_race_get_state(fvr_race race, fvr_race_state *state);

/* Exact race states, cheap to keep (one per tick is fine). Restoring keeps
 * the current controls. Snapshots belong to their race. */
FVR_API fvr_result fvr_race_save(fvr_race race, fvr_snapshot *snapshot);
FVR_API fvr_result fvr_race_restore(fvr_race race, fvr_snapshot snapshot);
FVR_API uint32_t fvr_snapshot_time_ms(fvr_snapshot snapshot);
FVR_API void fvr_snapshot_destroy(fvr_snapshot snapshot);

#define FVR_RACE_VIEW_HUD 0x1u       /* draw TMUF's race HUD */
#define FVR_RACE_VIEW_REWINDING 0x2u /* showing an earlier moment than before */
#define FVR_RACE_VIEW_RESET 0x4u     /* the race jumped: cameras and effects start afresh */
#define FVR_RACE_VIEW_INTERFACE_TIME 0x8u /* interface_time_ms is given */
#define FVR_RACE_VIEW_NO_CAR 0x10u   /* leave the race's car out (a host draws its own) */

typedef struct fvr_race_view {
    uint32_t size;
    uint32_t flags;  /* FVR_RACE_VIEW_* */
    /* TMUF's race camera, keys 1-3 (0: 1). */
    uint32_t camera;
    /* Shows the race from this camera instead (NULL: the race camera). */
    const fvr_camera *view_camera;
    /* Presentation clock, ms since the countdown began (the race starts at
     * 2600 ms); scene animation follows it. */
    double clock_ms;
    /* Between the last tick and the next, 0 to 1. */
    float tick_blend;
    /* The clock UI effects (countdown cues) fade on, ms from any monotonic
     * origin, with FVR_RACE_VIEW_INTERFACE_TIME; otherwise wall time. Give
     * it for deterministic recordings; don't stop it when clock_ms pauses. */
    int64_t interface_time_ms;
} fvr_race_view;

/* Draws the race as it stands into the target. */
FVR_API fvr_result fvr_race_render(fvr_race race, fvr_target target,
                                   const fvr_race_view *view,
                                   const fvr_submit *submit);

/* --- shown over the race ------------------------------------------------ */

typedef struct fvr_ghost_pose {
    uint32_t size;
    float position[3];
    float rotation[4]; /* x, y, z, w */
    float brake;       /* 0 to 1: brake lights */
} fvr_ghost_pose;

/* A ghost car following poses taken every 10 ms from race time 0, as
 * fvr_race_get_state gives them; count 0 hides it. */
FVR_API fvr_result fvr_race_set_ghost(fvr_race race, const fvr_ghost_pose *poses,
                                      uint32_t count);
/* Holds the ghost at a pose instead (NULL: it follows its poses again). */
FVR_API fvr_result fvr_race_hold_ghost(fvr_race race, const fvr_ghost_pose *pose);

#define FVR_MOTION_GROUND 0u
#define FVR_MOTION_SLIDING 1u
#define FVR_MOTION_AIR 2u
#define FVR_MOTION_WALL 3u

#define FVR_ROUTE_POINT_GATE 0x1u /* a checkpoint or the finish is crossed */
#define FVR_ROUTE_POINT_RING 0x2u /* a ring on the road marks this tick */

/* One point of a route, one per 10 ms tick: on the road under the car. */
typedef struct fvr_route_point {
    uint32_t size;
    float position[3];
    float rotation[4];  /* x, y, z, w */
    uint32_t motion;    /* FVR_MOTION_*: colors the route */
    uint32_t flags;     /* FVR_ROUTE_POINT_* */
} fvr_route_point;

#define FVR_ROUTE_LIVE 0u  /* the route a player follows, a full band */
#define FVR_ROUTE_BEST 1u  /* a route proposed in its place, in gold */
#define FVR_ROUTE_FAINT 2u /* a hair-thin trace */
#define FVR_ROUTE_THIN 3u  /* a line of its own color */

typedef struct fvr_route {
    uint32_t size;
    const fvr_route_point *points; /* strided by points[0].size */
    uint32_t point_count;
    uint32_t style;    /* FVR_ROUTE_* */
    float color[3];    /* a thin route's color, linear RGB */
} fvr_route;

/* Routes drawn on the race, faint ones first and the best last; the scene
 * hides them where they pass behind. count 0 hides them all. */
FVR_API fvr_result fvr_race_set_routes(fvr_race race, const fvr_route *routes,
                                       uint32_t count);

typedef struct fvr_hologram_vertex {
    uint32_t size;
    float position[3];
    float normal[3];
    float u, v;
} fvr_hologram_vertex;

/* A mesh for holograms: triangles, three indices each. */
FVR_API fvr_result fvr_race_create_hologram_mesh(fvr_race race,
                                                 const fvr_hologram_vertex *vertices,
                                                 uint32_t vertex_count,
                                                 const uint32_t *indices,
                                                 uint32_t index_count,
                                                 uint32_t *mesh);
/* Removes the mesh and its holograms. */
FVR_API fvr_result fvr_race_destroy_hologram_mesh(fvr_race race, uint32_t mesh);

#define FVR_HOLOGRAM_SHELL 0u /* a light shell, bright at its rim */
#define FVR_HOLOGRAM_SOLID 1u /* lit, faces towards the eye */
#define FVR_HOLOGRAM_PANEL 2u /* an energy panel sized by scale x, y */
#define FVR_HOLOGRAM_CAR 3u   /* a car of light that hides what is behind */
#define FVR_HOLOGRAM_GLOW 4u  /* a beam fading along v */

#define FVR_HOLOGRAM_ON_TOP 0x1u /* drawn over everything */

typedef struct fvr_hologram {
    uint32_t size;
    uint32_t mesh;      /* from fvr_race_create_hologram_mesh; 0: the race's car */
    float position[3];
    float rotation[4];  /* x, y, z, w; all 0: identity */
    float scale[3];     /* all 0: 1 */
    float color[4];     /* linear RGB and opacity */
    uint32_t look;      /* FVR_HOLOGRAM_* looks */
    float emphasis;     /* 0 to 1: brighter, a breathing rim */
    uint32_t flags;     /* FVR_HOLOGRAM_ON_TOP */
} fvr_hologram;

FVR_API fvr_result fvr_race_set_holograms(fvr_race race, const fvr_hologram *holograms,
                                          uint32_t count);

/* Where a world point showed in the last race frame, in pixels from the
 * target's top left; FVR_ERROR_NOT_READY when it was behind the camera or
 * nothing was drawn yet. */
FVR_API fvr_result fvr_race_project(fvr_race race, const float point[3], float pixel[2]);
/* The ray from the eye through a pixel of the last race frame. */
FVR_API fvr_result fvr_race_ray(fvr_race race, float x, float y, float origin[3],
                                float direction[3]);
/* The camera the last race frame was shown from. */
FVR_API fvr_result fvr_race_last_camera(fvr_race race, fvr_camera *camera);

/* --- replays --------------------------------------------------------------- */

typedef struct fvr_replay_t *fvr_replay;

/* Reads a .Replay.Gbx: its track, driver, finish, and controls on the race
 * timeline (as fvr_race_set_controls takes them). */
FVR_API fvr_result fvr_replay_read(fvr_context context, const void *bytes, size_t byte_count,
                                   fvr_replay *replay);
FVR_API void fvr_replay_destroy(fvr_replay replay);
/* The Challenge.Gbx the replay carries, byte for byte, as fvr_map_desc and
 * fvr_race_create take it. The bytes live until fvr_replay_destroy;
 * FVR_ERROR_LOAD when the replay carries none. */
FVR_API fvr_result fvr_replay_get_challenge(fvr_replay replay, const void **bytes,
                                            size_t *byte_count);

typedef struct fvr_replay_info {
    uint32_t size;
    const char *track_uid;
    const char *track_name;
    const char *player;
    uint32_t finished;   /* 1 when the replay records a finish */
    uint32_t finish_ms;
    /* control_count events, each controls[0].size bytes (this library's
     * fvr_control_event). */
    const fvr_control_event *controls;
    uint32_t control_count;
} fvr_replay_info;

/* Strings and controls live as long as the replay. */
FVR_API fvr_result fvr_replay_get_info(fvr_replay replay, fvr_replay_info *info);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* FOREVERVIEWER_RENDER_RACE_H */

/* Spring animation (SwiftUI-style parameters: response = period in seconds,
 * damping = fraction of critical damping). */
#ifndef ANIM_H
#define ANIM_H
#include <math.h>

typedef struct {
    float x, v, target;
} Spring;

#define SPRING_MOVE 0.32f, 0.86f   /* focus and scroll */
#define SPRING_POP 0.28f, 0.62f    /* focus scale, slight overshoot */
#define SPRING_FADE 0.22f, 1.0f    /* cross-fades */

static inline void spring_set(Spring *s, float target) { s->target = target; }

static inline void spring_snap(Spring *s, float x)
{
    s->x = s->target = x;
    s->v = 0;
}

static inline void spring_step(Spring *s, float dt, float response, float damping)
{
    const float w = 2.0f * (float)M_PI / response;
    const float k = w * w, c = 2.0f * damping * w;
    int n = (int)ceilf(dt / 0.004f);
    if (n < 1)
        n = 1;
    const float h = dt / (float)n;
    for (int i = 0; i < n; i++) {
        float a = -k * (s->x - s->target) - c * s->v;
        s->v += a * h;
        s->x += s->v * h;
    }
    if (fabsf(s->x - s->target) < 0.0005f && fabsf(s->v) < 0.005f) {
        s->x = s->target;
        s->v = 0;
    }
}

static inline int spring_moving(const Spring *s) { return s->x != s->target || s->v != 0; }

#endif

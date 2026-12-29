#include "gest.h"
#include <math.h>

static float squash(float v) { return v / (1 + fabsf(v)); }      // strong and weak versions stay comparable

bool gest_take(const float (*raw)[GAXES], int n, take_t *out)
{
    if (n < 8 || n > GRAW) return false;
    float turn = 0, push = 0;
    for (int i = 0; i < n; i++) {
        const float *r = raw[i];
        turn = fmaxf(turn, sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]));
        push = fmaxf(push, sqrtf(r[3] * r[3] + r[4] * r[4] + r[5] * r[5]));
    }
    if (turn < 90 && push < 0.5f) return false;                  // just fidgeting
    for (int k = 0; k < GP; k++) {
        float at = (float)k * (n - 1) / (GP - 1);
        int i = (int)at;
        float f = at - i;
        for (int a = 0; a < GAXES; a++) {
            float v = raw[i][a] * (1 - f) + raw[i + 1 < n ? i + 1 : i][a] * f;
            out->p[k][a] = (int8_t)lrintf(120 * squash(v / (a < 3 ? 200 : 0.8f)));
        }
    }
    out->len = n;
    return true;
}

float gest_distance(const take_t *a, const take_t *b)            // dynamic time warping: timing may wander a little
{
    enum { BAND = 6 };
    float row[2][GP + 1];
    for (int j = 0; j <= GP; j++) row[0][j] = j ? 1e9f : 0;
    for (int i = 1; i <= GP; i++) {
        float *now = row[i & 1], *was = row[~i & 1];
        for (int j = 0; j <= GP; j++) now[j] = 1e9f;
        for (int j = i > BAND ? i - BAND : 1; j <= GP && j <= i + BAND; j++) {
            int s = 0;
            for (int x = 0; x < GAXES; x++) { int d = a->p[i - 1][x] - b->p[j - 1][x]; s += d * d; }
            now[j] = sqrtf(s) / 120 + fminf(was[j - 1], fminf(was[j], now[j - 1]));
        }
    }
    return row[GP & 1][GP] / GP * (1 + 0.5f * fabsf(logf((float)a->len / b->len)));
}

static float near2(const gmodel_t *m, const take_t *t, int skip)
{
    float a = 1e9f, b = 1e9f;
    for (int i = 0; i < m->n; i++) {
        if (i == skip) continue;
        float d = gest_distance(&m->take[i], t);
        if (d < a) { b = a; a = d; } else if (d < b) b = d;
    }
    return b > 1e8f ? a : (a + b) / 2;
}
float gest_score(const gmodel_t *m, const take_t *t) { return near2(m, t, -1); }

void gest_fit(gmodel_t *m)
{
    float worst = 0;
    for (int i = 0; i < m->n; i++) worst = fmaxf(worst, near2(m, &m->take[i], i));
    m->limit = fminf(0.36f, fmaxf(0.14f, worst * 1.2f + 0.02f));
}

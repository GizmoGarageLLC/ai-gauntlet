// Draws an eye in the style of a Portal personality core: a disc of small lit squares with a tall slot
// for a pupil, in a square black socket with metal lids, inside a worn square case of black metal. Plain C, no hardware.
#include "eye.h"
#include <math.h>

#define N 480
#define MID 240
#define SOCKET 186
#define DISC 158.0f
#define PITCH 14             // one lit square plus its 2 px gap
#define HALF 14              // squares each side of the middle

static uint16_t rgb565(int r, int g, int b)
{
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

static uint16_t lit(uint32_t rgb, float k)       // 0 black .. 1 full colour .. 2 white
{
    float m = k < 0 ? 0 : k < 1 ? k : 1, w = k > 1 ? (k > 2 ? 1 : k - 1) : 0;
    int c[3];
    for (int i = 0; i < 3; i++) {
        int ch = (rgb >> (16 - 8 * i)) & 255;
        c[i] = ch * m + (255 - ch) * w;
    }
    return rgb565(c[0], c[1], c[2]);
}

static float noise(uint32_t x, uint32_t y)
{
    uint32_t n = x * 374761393u + y * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return ((n ^ (n >> 16)) & 1023) / 1023.0f;
}

static float smooth(float x, float y)
{
    int ix = (int)x, iy = (int)y;
    float fx = x - ix, fy = y - iy;
    float a = noise(ix, iy) * (1 - fx) + noise(ix + 1, iy) * fx;
    float b = noise(ix, iy + 1) * (1 - fx) + noise(ix + 1, iy + 1) * fx;
    return a * (1 - fy) + b * fy;
}

// Inside the socket the picture is the lids' metal; around it is the square case.
void eye_make_metal(uint16_t *metal)
{
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float u = x - MID + 0.5f, v = y - MID + 0.5f, au = fabsf(u), av = fabsf(v), q = fmaxf(au, av);
        float nx = au > av ? (u > 0 ? 1 : -1) : 0, ny = au > av ? 0 : (v > 0 ? 1 : -1);   // which side of the frame
        float wear = 14 * (smooth(x / 38.0f, y / 38.0f) - 0.5f) + 7 * (noise(x, y / 5) - 0.5f);
        if (smooth(x / 9.0f + 50, y / 9.0f) > 0.87f) wear -= 20;               // chips
        float g;
        if (q < SOCKET) {
            g = 98 - v * 0.03f + wear;
        } else if (q < SOCKET + 7) {
            g = 30 + 34 * ny + 12 * nx;                                        // inner lip, lit from above
        } else if (q < 236) {
            g = 116 - 24 * ny - 10 * nx + wear;
            float sx = au - 214, sy = av - 214, sr = sqrtf(sx * sx + sy * sy);
            if (sr < 10) g = sr > 8 ? 28 : fabsf(u * v > 0 ? sx - sy : sx + sy) < 2.2f ? 30 : 138 - 3 * sy;   // screws
            else if (fabsf(au - av) < 1.2f) g = 40;                            // mitred corners
            else if (au < 2.5f) g = 22;                                        // seams
            else if (au < 9 && av > 204 && av < 222) g = 74;
            else if (av < 1.5f) g = 30;
        } else {
            g = 16;
        }
        // Off-black metal. The screen glows, so a level of 32 already reads as grey: surfaces stay at 16, chips and
        // recesses go darker, thin edges and screws lighter. Equal steps of 8 keep it neutral in RGB565.
        bool edge = (q >= SOCKET + 7 && q < SOCKET + 9) || (q > 234 && q < 236);
        bool screw = q > SOCKET + 9 && q < 234 && hypotf(au - 214, av - 214) < 8 && g > 100;
        int k = edge ? (ny < 0 ? 6 : 4) : screw ? 4 : g > 143 ? 3 : g > 78 ? 2 : g > 45 ? 1 : 0;
        metal[y * N + x] = rgb565(k * 8, k * 8, k * 8);
    }
}

void eye_draw(uint16_t *wire, const uint16_t *metal, const eye_t *e, bool all)
{
    static uint16_t cell[2 * HALF][2 * HALF], halo[32];
    static int16_t top[N], bot[N];
    const float R = DISC * e->zoom;
    const int cx = MID + (int)lrintf(e->lx * 22), cy = MID + (int)lrintf(e->ly * 22);
    const bool dead = e->mode == EYE_ERROR;

    // pupil: a slot 2 squares wide and 7 tall that leads the eye's movement
    int px = (int)lrintf(e->lx * 2.4f), py = (int)lrintf(e->ly * 2.4f);
    int ph = e->zoom > 1.04f ? 5 : 7;
    if (e->mode == EYE_SPEAK) ph += (int)(e->level * 4);
    float sweep = fmodf(e->t * 7, 2 * HALF + 10) - 5;
    for (int gy = 0; gy < 2 * HALF; gy++) for (int gx = 0; gx < 2 * HALF; gx++) {
        float u = gx - HALF + 0.5f, v = gy - HALF + 0.5f, r = sqrtf(u * u + v * v) * PITCH / R;
        float k = 1.12f - 0.52f * r * r + 0.10f * (noise(gx, gy) - 0.5f);
        k += 0.05f * sinf(e->t * 2.2f + gy * 0.9f);                            // slow shimmer down the rows
        if (e->mode == EYE_LISTEN) k += (0.12f + 0.45f * e->level) * cosf(r * 11 - e->t * 9);
        if (e->mode == EYE_SPEAK) k += 0.55f * e->level * (1 - r) - 0.08f;
        if (e->mode == EYE_THINK) k = k * 0.72f + 0.75f * fmaxf(0, 1 - fabsf(gy - sweep) / 3);
        if (dead) k *= noise(gx + 7, gy + (int)(e->t * 6) * 31) > 0.35f ? 0.42f : 0.08f;
        int qx = gx - HALF - px, qy = 2 * (gy - HALF - py) + 1;
        if (qx >= -1 && qx <= 0 && qy > -ph && qy < ph) k = 0.07f;
        cell[gy][gx] = lit(e->rgb, fmaxf(k, 0.04f) * e->glow);
    }
    const uint16_t gap = lit(e->rgb, (dead ? 0.05f : 0.20f) * e->glow);
    for (int i = 0; i < 32; i++) halo[i] = lit(e->rgb, 0.26f * e->glow * (1 - i / 32.0f) * (1 - i / 32.0f) * (dead ? 0.3f : 1));

    for (int x = 0; x < N; x++) {
        top[x] = MID - (int)(e->top * (SOCKET + 14)) + (int)((x - MID) * e->slant);
        bot[x] = MID + (int)(e->bot * (SOCKET + 14));
        if (top[x] > bot[x]) top[x] = bot[x];
    }
    const int far = (int)((R + 32) * (R + 32));
    for (int y = 0; y < N; y++) {
        static uint16_t p[N];                                                  // fast internal memory
        uint16_t *o = wire + y * N;
        const uint16_t *m = metal + y * N;
        if (all) for (int x = 0; x < N; x++) o[x] = __builtin_bswap16(m[x]);
        int dy = y - MID, ey = y - cy;
        if (dy < -SOCKET || dy >= SOCKET) continue;
        int w = SOCKET, in = (int)(R * R) - ey * ey;
        int dw = in > 0 ? (int)sqrtf(in) : -1;
        int my = ey + HALF * PITCH, row = my / PITCH, sy = my % PITCH;
        bool rowgap = sy >= PITCH - 2;
        for (int x = MID - w; x < MID + w; x++) {
            int a = top[x] - y, b = y - bot[x], ex = x - cx;
            if (a > 0 || b > 0) {                                              // metal lids with a lit edge
                int d = a > 0 ? a : b;
                if (d < 4) p[x] = 0;
                else if (d < 9) p[x] = a > 0 ? rgb565(56, 56, 56) : rgb565(40, 40, 40);
                else p[x] = m[x];
                continue;
            }
            uint16_t c;
            if (ex > -dw && ex < dw) {
                int mx = ex + HALF * PITCH;
                c = rowgap || mx % PITCH >= PITCH - 2 ? gap : cell[row][mx / PITCH];
            } else {
                int d2 = ex * ex + ey * ey, d = d2 < far ? (int)(sqrtf(d2) - R) : 32;
                c = d < 0 ? gap : d < 32 ? halo[d] : 0;
            }
            if (a > -12 && e->top < 0.95f) c = (c >> 1) & 0x7BEF;              // the lid's shadow
            p[x] = c;
        }
        for (int x = MID - w; x < MID + w; x++) o[x] = __builtin_bswap16(p[x]);
    }
}

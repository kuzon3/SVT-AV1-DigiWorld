/* DigiWorld luma-only film grain. The input scan keeps statistics for at most
 * two groups. Only AV1 grain events survive the scan. No source pictures or
 * synthesized pixels enter motion prediction or the encoder's filters. */
#include "dw_media.h"
#include "../Lib/Codec/grainSynthesis.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { BINS = 10, GROUP = 161, WINDOW = 2 * GROUP, PATCHES = 690,
       PROFILE_MAX = ((WINDOW + 7) / 8) * 2680 };
static const int center[BINS] = {24,40,64,96,128,160,192,216,229,232};
static const double radius[BINS] = {8,10,14,18,18,18,16,10,2,1.6};
typedef struct {
    int count, support[BINS], reliable;
    double rms, median, local[BINS];
} Sample;
typedef struct { double sd, corr; } Texture;
typedef struct { double y[BINS]; } Curve;
typedef struct {
    Sample samples[WINDOW];
    Texture tiles[PROFILE_MAX];
    double scratch[PROFILE_MAX];
    double cost[GROUP][GROUP];
    int frames, used, tiles_used, active, group;
    uint16_t seed;
    FilmGrainEntry *tail;
} GrainScan;

static int compare_double(const void *x, const void *y) {
    double a = *(const double *)x, b = *(const double *)y;
    return (a > b) - (a < b);
}

static double percentile(double *v, int n, double fraction) {
    qsort(v, n, sizeof(*v), compare_double);
    double pos = (n - 1) * fraction;
    int k = (int)pos;
    return v[k] + (pos - k) * (v[(int)ceil(pos)] - v[k]);
}

/* Remove an affine plane before estimating correlation between adjacent pixels. */
static void profile_tile(GrainScan *s, const uint16_t *p) {
    double v[256], mean = 0, ax = 0, ay = 0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            double a = p[y * 1920 + x] * .25;
            v[y * 16 + x] = a;
            mean += a;
            ax += a * (x - 7.5);
            ay += a * (y - 7.5);
        }
    }
    mean /= 256;
    if (mean <= 17 || mean >= 234) return;
    ax /= 5440;
    ay /= 5440;
    double var = 0, cov = 0;
    for (int j = 0; j < 256; ++j) {
        double d = v[j] -= mean + ax * (j % 16 - 7.5) + ay * (j / 16 - 7.5);
        if (fabs(d) >= 13) return;
        var += d * d;
        if (j % 16) cov += d * v[j - 1];
        if (j >= 16) cov += d * v[j - 16];
    }
    var /= 256;
    if (var > .045 && var < 36 && s->tiles_used < PROFILE_MAX) {
        Texture *t = &s->tiles[s->tiles_used++];
        t->sd = sqrt(var);
        t->corr = cov / (480 * var);
    }
}

static double correlation(GrainScan *s) {
    if (s->tiles_used <= 250) return 0;
    for (int i = 0; i < s->tiles_used; ++i) s->scratch[i] = s->tiles[i].sd;
    double sd = percentile(s->scratch, s->tiles_used, .4);
    int n = 0;
    for (int i = 0; i < s->tiles_used; ++i) {
        Texture t = s->tiles[i];
        if (t.sd >= .6 * sd && t.sd < 1.5 * sd) s->scratch[n++] = t.corr;
    }
    return n ? fmin(.85, fmax(0, percentile(s->scratch, n, .5))) : 0;
}

/* One 16x16 tile per 64x48 pixels. Work in 8-bit equivalent units. */
static void measure(Sample *a, const uint16_t *src) {
    double energy[PATCHES], total = 0;
    int textured = 0;
    memset(a, 0, sizeof(*a));
    for (int y = 4; y <= 1060; y += 48) {
        for (int x = 16; x <= 1904; x += 64) {
            const uint16_t *p = src + y * 1920 + x;
            int low = 1024, high = 0, sum = 0, squares = 0;
            for (int j = 0; j < 16; ++j) {
                for (int k = 0; k < 16; ++k) {
                    int v = p[j * 1920 + k];
                    if (v < low) low = v;
                    if (v > high) high = v;
                    sum += v;
                    squares += v * v;
                }
            }
            double mu = sum / 1024.;
            if (mu <= 18 || mu >= 234 || high - low >= 96 || squares / 4096. - mu * mu >= 25) continue;
            double h = 0;
            for (int j = 1; j < 15; ++j) {
                for (int k = 1; k < 15; ++k) {
                    const uint16_t *q = p + j * 1920 + k;
                    int d = 4 * q[0] - q[-1] - q[1] - q[1920] - q[-1920];
                    h += d * d;
                }
            }
            h /= 196 * 256;
            energy[a->count++] = h;
            total += h;
            textured += h > .105;
            for (int b = 0; b < BINS; ++b) {
                if (fabs(mu - center[b]) < radius[b]) {
                    ++a->support[b];
                    a->local[b] += h;
                }
            }
        }
    }
    if (a->count) {
        a->rms = sqrt(total / a->count);
        a->median = sqrt(percentile(energy, a->count, .5));
        a->reliable = a->count >= 24 && a->median > .47 && textured > .84 * a->count;
    }
    for (int b = 0; b < BINS; ++b)
        if (a->support[b]) a->local[b] = sqrt(a->local[b] / a->support[b]);
}

static int amplitude(GrainScan *s, int i, double norm, Curve *out) {
    Sample *a = s->samples + i;
    if (a->count < 16 || a->median < .2) return 0;
    int n = 0, good = 0;
    double near_rms[3];
    for (int j = i - 24; j <= i + 24; ++j)
        if (j >= 0 && j < s->used) { good += s->samples[j].reliable; ++n; }
    if (good < .23 * n) return 0;
    n = 0;
    for (int j = i - 1; j <= i + 1; ++j)
        if (j >= 0 && j < s->used) near_rms[n++] = s->samples[j].rms;
    double anchor = .9 * a->rms + .1 * percentile(near_rms, n, .5);
    double strength[BINS];
    for (int b = 0; b < BINS; ++b) {
        double w = fmin(1, a->support[b] / 60.);
        strength[b] = fmin(1.55, (1 - w) * anchor + w * fmin(a->local[b], 1.4 * anchor));
    }
    strength[8] = fmin(strength[8], a->support[8] < 30 ? .82 * strength[7] : anchor);
    strength[9] = fmin(strength[9], a->support[9] < 30 ? .44 * strength[7] : .9 * anchor);
    for (int b = 0; b < BINS; ++b) out->y[b] = nearbyint(strength[b] * norm * .98);
    return 1;
}

/* Original two-profile selection. Both representatives must be real source curves. */
static void pair_profiles(GrainScan *s, const int *ids, const Curve *x, int n, Curve *out) {
    for (int i = 0; i < n; ++i) {
        double sum = 0;
        for (int b = 0; b < BINS; ++b) sum += s->samples[ids[i]].support[b] + .1;
        for (int j = 0; j < n; ++j) {
            double cost = 0;
            for (int b = 0; b < BINS; ++b) {
                double d = x[i].y[b] - x[j].y[b];
                cost += d * d * ((s->samples[ids[i]].support[b] + .1) / sum);
            }
            s->cost[i][j] = cost;
        }
    }
    double best = HUGE_VAL;
    int first = 0, second = 0;
    for (int j = 0; j < n; ++j) {
        for (int k = j; k < n; ++k) {
            double score = 0;
            for (int i = 0; i < n; ++i)
                score += s->cost[i][j] < s->cost[i][k] ? s->cost[i][j] : s->cost[i][k];
            if (score < best) { best = score; first = j; second = k; }
        }
    }
    for (int i = 0; i < n; ++i)
        out[i] = x[s->cost[i][first] <= s->cost[i][second] ? first : second];
}

/* Minimize weighted strength error plus the change in signed error.
 * A genuine change in the source does not by itself incur a switching cost. */
static double assign_profiles(const int *ids, const Curve *x, const Curve *weights, int n,
                              const Curve *profiles, int *label) {
    int prev[GROUP][2];
    double score[2] = {0}, last[2] = {0};
    for (int i = 0; i < n; ++i) {
        double next[2], bias[2] = {0};
        for (int j = 0; j < 2; ++j) {
            double loss = 0;
            for (int b = 0; b < BINS; ++b) {
                double d = (profiles[j].y[b] - x[i].y[b]) / fmax(x[i].y[b], 8);
                loss += weights[i].y[b] * d * d;
                bias[j] += weights[i].y[b] * d;
            }
            double cost[2];
            for (int k = 0; k < 2; ++k) {
                double d = last[k] - bias[j];
                cost[k] = score[k] + ((i && ids[i] == ids[i - 1] + 1) ? .24 * d * d : 0);
            }
            prev[i][j] = cost[1] < cost[0];
            next[j] = loss + cost[prev[i][j]];
        }
        memcpy(score, next, sizeof(score));
        memcpy(last, bias, sizeof(last));
    }
    label[n - 1] = score[1] < score[0];
    for (int i = n - 1; i > 0; --i) label[i - 1] = prev[i][label[i]];
    return score[label[n - 1]];
}

static void fit_profiles(GrainScan *s, const int *ids, const Curve *x, int n, Curve *out) {
    static const double ranks[][2] = {{.22,.78},{.10,.63},{.40,.90}};
    Curve weights[GROUP];
    int label[GROUP];
    double best = HUGE_VAL;
    for (int i = 0; i < n; ++i) {
        double sum = 0;
        for (int b = 0; b < BINS; ++b) sum += (weights[i].y[b] = s->samples[ids[i]].support[b] + .05);
        for (int b = 0; b < BINS; ++b) weights[i].y[b] /= sum;
    }
    for (int r = 0; r < 3; ++r) {
        Curve profiles[2];
        for (int b = 0; b < BINS; ++b) {
            for (int i = 0; i < n; ++i) s->scratch[i] = x[i].y[b];
            for (int j = 0; j < 2; ++j) profiles[j].y[b] = percentile(s->scratch, n, ranks[r][j]);
        }
        for (int pass = 0; pass < 9; ++pass) {
            double cost = assign_profiles(ids, x, weights, n, profiles, label);
            if (cost < best) {
                best = cost;
                for (int i = 0; i < n; ++i) out[i] = profiles[label[i]];
            }
            int changed = 0;
            for (int j = 0; j < 2; ++j) {
                for (int b = 0; b < BINS; ++b) {
                    double sum = 0, mass = 0;
                    for (int i = 0; i < n; ++i) {
                        if (label[i] != j) continue;
                        double scale = fmax(x[i].y[b], 8);
                        double w = weights[i].y[b] / (scale * scale);
                        sum += w * x[i].y[b];
                        mass += w;
                    }
                    if (!mass) continue;
                    double v = nearbyint(sum / mass);
                    changed |= v != profiles[j].y[b];
                    profiles[j].y[b] = v;
                }
            }
            if (!changed) break;
        }
    }
}

static void match_source(const Sample *a, double norm, const Curve *x, Curve *out) {
    double goal[BINS], num = 0, den = 0;
    for (int b = 0; b < BINS; ++b) {
        double total = out->y[b] = nearbyint(out->y[b]) + x->y[b];
        goal[b] = fmin(a->local[b], a->rms * 1.4) * norm;
        num += a->support[b] * total * goal[b];
        den += a->support[b] * total * total;
    }
    double gain = num / fmax(1, den);
    for (int b = 0; b < BINS; ++b) {
        double shape = out->y[b] * gain;
        double target = shape + (goal[b] - shape) * (a->support[b] / (a->support[b] + 55.));
        double mid = fmin(1, fmax(0, (center[b] - 64) / 64.)) * fmin(1, fmax(0, (216 - center[b]) / 24.));
        out->y[b] = nearbyint(fmin(1.24 * x->y[b], target * (1 - .025 * mid)));
    }
}

static int add_event(EbConfig *cfg, GrainScan *s, int frame, const Curve *curve, double rho) {
    FilmGrainEntry *e = calloc(1, sizeof(*e));
    if (!e) return 0;
    /* Use frame indices until the demuxer has finalized the frame clock. */
    e->start_time = frame;
    AomFilmGrain *g = &e->grain;
    g->apply_grain = g->update_parameters = g->overlap_flag = 1;
    g->bit_depth = 10;
    g->random_seed = s->seed;
    g->ar_coeff_lag = g->grain_scale_shift = 1;
    g->ar_coeff_shift = 7;
    g->scaling_shift = 10;
    g->cb_mult = g->cr_mult = g->cb_luma_mult = g->cr_luma_mult = 128;
    g->cb_offset = g->cr_offset = 256;
    g->num_y_points = 14;
    g->scaling_points_y[1][0] = 16;
    for (int b = 0; b < BINS; ++b) {
        g->scaling_points_y[b + 2][0] = center[b];
        g->scaling_points_y[b + 2][1] = (int)fmin(255, curve->y[b]);
    }
    g->scaling_points_y[12][0] = 235;
    g->scaling_points_y[13][0] = 255;
    g->ar_coeffs_y[0] = (int)nearbyint(-rho * rho * 128);
    g->ar_coeffs_y[1] = g->ar_coeffs_y[3] = (int)nearbyint(rho * 128);
    if (!svt_aom_film_grain_params_valid(g)) { free(e); return 0; }
    if (s->tail) s->tail->next = e;
    else cfg->fgs_table.head = e;
    s->tail = e;
    ++s->active;
    return 1;
}

static int flush_window(EbConfig *cfg, GrainScan *s) {
    if (!s->used) return 1;
    double rho = correlation(s);
    double norm = 64 * (1 - rho * rho) / sqrt(1.25 - 2 * rho + .75 * rho * rho);
    for (int i = 0; i < s->used; ++i) s->scratch[i] = (double)s->samples[i].count / PATCHES;
    int flat = percentile(s->scratch, s->used, .10) > .89;
    for (int start = 0; start < s->used; start += s->group) {
        int ids[GROUP], n = 0, end = start + s->group;
        Curve x[GROUP], out[GROUP];
        if (end > s->used) end = s->used;
        for (int i = start; !flat && i < end; ++i)
            if (amplitude(s, i, norm, &x[n])) ids[n++] = i;
        if (n) {
            if (cfg->grain_preservation == 2) fit_profiles(s, ids, x, n, out);
            else pair_profiles(s, ids, x, n, out);
        }
        int j = 0;
        for (int i = start; i < end; ++i) {
            if (j < n && i == ids[j]) {
                if (cfg->grain_preservation == 2) match_source(&s->samples[i], norm, &x[j], &out[j]);
                if (cfg->grain_preservation == 3)
                    for (int b = 0; b < BINS; ++b) out[j].y[b] += x[j].y[b];
                if (!add_event(cfg, s, s->frames - s->used + i, &out[j], rho)) return 0;
                ++j;
            }
            s->seed += 3381;
            if (!s->seed) s->seed = 7391;
        }
    }
    s->used = s->tiles_used = 0;
    return 1;
}

int dw_grain_frame(EbConfig *cfg, const uint16_t *luma) {
    GrainScan *s = cfg->grain_scan;
    if (!s) {
        s = calloc(1, sizeof(*s));
        if (!s) return 0;
        cfg->grain_scan = s;
        s->seed = 21417;
        int ip = cfg->config.intra_period_length;
        s->group = !cfg->config.multiply_keyint && ip >= 0 && ip < GROUP ? ip + 1 : GROUP;
    }
    if (s->frames >= 1000000) return 0;
    if (s->used % 8 == 3)
        for (int y = 4; y <= 1060; y += 16)
            for (int x = 0; x <= 1904; x += 48) profile_tile(s, luma + y * 1920 + x);
    measure(&s->samples[s->used++], luma);
    ++s->frames;
    return s->used < (WINDOW / s->group) * s->group || flush_window(cfg, s);
}

int dw_grain_finish(EbConfig *cfg) {
    GrainScan *s = cfg->grain_scan;
    const EbSvtAv1EncConfiguration *c = &cfg->config;
    if (!s || s->frames != cfg->frames_to_be_encoded || !c->frame_rate_numerator ||
        !c->frame_rate_denominator || !flush_window(cfg, s)) return 0;
    FilmGrainTable *t = &cfg->fgs_table;
    for (FilmGrainEntry *e = t->head; e; e = e->next) {
        uint64_t frame = e->start_time;
        e->start_time = (uint64_t)((long double)frame * 10000000 * c->frame_rate_denominator / c->frame_rate_numerator);
        e->end_time = (uint64_t)((long double)(frame + 1) * 10000000 * c->frame_rate_denominator / c->frame_rate_numerator);
    }
    if (t->head) {
        t->current = t->head;
        t->seed = t->head->grain.random_seed;
        cfg->config.fgs_table = &t->head->grain;
    }
    fprintf(stderr, "DigiWorld: grain preservation %d, %d/%d frames, %d-frame profile groups, luma only.\n",
            cfg->grain_preservation, s->active, s->frames, s->group);
    free(s);
    cfg->grain_scan = NULL;
    return 1;
}

// EN: stats.c - search counters and locks (see stats.h).
// RU: stats.c - счётчики поиска и блокировки (см. stats.h).
#include "sv.h"
#include "pattern.h"
#include "stats.h"
#include <math.h>

int verified, skipped;
int hits_found;
int unverified_hint_printed;
int dumped;
FILE *dump_fp;
double total_done;
int wait_printed;
double session_start_done, session_start_time;
char hit_files[64][300];
int n_hit_files;

mutex_t hit_lock, stat_lock;

int target_done_locked(const Target *t) {
    if (!t->count_given) return 0;
    if (t->all_patterns) { // EN: --all-patterns: every pattern variant needs its own --count hits
                           // RU: --all-patterns: каждому варианту шаблона нужно своё число --count хитов
        for (int k = 0; k < t->n_pre; k++)
            if (t->pre_hits[k] < t->count) return 0;
        for (int k = 0; k < t->n_suf; k++)
            if (t->suf_hits[k] < t->count) return 0;
        return 1;
    }
    return (uint64_t)t->hits >= t->count;
}

int target_fills_pattern_locked(const Target *t, const char addr[49]) {
    if (!t->all_patterns || !t->count_given) return 1;
    for (int k = 0; k < t->n_pre; k++)
        if (pattern_matches(&t->pre[k], addr) && t->pre_hits[k] < t->count) return 1;
    for (int k = 0; k < t->n_suf; k++)
        if (pattern_matches(&t->suf[k], addr) && t->suf_hits[k] < t->count) return 1;
    return 0;
}

void target_count_pattern_hits_locked(Target *t, const char addr[49]) {
    for (int k = 0; k < t->n_pre; k++)
        if (pattern_matches(&t->pre[k], addr)) t->pre_hits[k]++;
    for (int k = 0; k < t->n_suf; k++)
        if (pattern_matches(&t->suf[k], addr)) t->suf_hits[k]++;
}

void target_count_pattern_hits_locked_both(Target *t, const char uq[49], const char eq[49]) {
    for (int k = 0; k < t->n_pre; k++)
        if (pattern_matches(&t->pre[k], uq) || pattern_matches(&t->pre[k], eq)) t->pre_hits[k]++;
    for (int k = 0; k < t->n_suf; k++)
        if (pattern_matches(&t->suf[k], uq) || pattern_matches(&t->suf[k], eq)) t->suf_hits[k]++;
}

int all_targets_done(void) {
    int done = 1;
    int nt = 0;
    mutex_lock(&stat_lock);
    const TargetSnapshot *snap = target_snap_peek_locked();
    const Target *ts = snap ? snap->targets : targets;
    nt = snap ? snap->n_targets : n_targets;
    for (int i = 0; i < nt; i++)
        if (!target_done_locked(&ts[i])) { done = 0; break; }
    mutex_unlock(&stat_lock);
    return nt > 0 && done;
}

double expected_tries_remaining(int *active_out) {
    int active = 0;
    double miss = 1;
    mutex_lock(&stat_lock);
    const TargetSnapshot *snap = target_snap_peek_locked();
    const Target *ts = snap ? snap->targets : targets;
    int nt = snap ? snap->n_targets : n_targets;
    for (int i = 0; i < nt; i++) {
        if (target_done_locked(&ts[i])) continue;
        active++;
        double p = (snap && snap->cached_prob) ? snap->cached_prob[i] : target_probability(&ts[i]);
        miss *= 1 - p;
    }
    mutex_unlock(&stat_lock);
    if (active_out) *active_out = active;
    return miss < 1 ? 1 / (1 - miss) : INFINITY;
}

TargetSnapshot *target_snap_acquire(void) {
    mutex_lock(&stat_lock);
    TargetSnapshot *snap = target_snap_acquire_locked();
    mutex_unlock(&stat_lock);
    return snap;
}

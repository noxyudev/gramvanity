// EN: lockdbg.h - debug-only in-process lock-order verification (docs/architecture.md
// EN: "Rules for new code", PR 1 item 10 / Stage 10). Built only with `make DEBUG_LOCKS=1`
// EN: (-DGV_LOCK_DEBUG); compiles to zero-overhead no-ops in release builds.
// EN: Enforced lock hierarchy:
// EN:   hit_lock        -> stat_lock
// EN:   checkpoint_lock -> stat_lock
// EN:   sched_lock      -> stat_lock
// EN:   finish_lock     -> checkpoint_lock -> stat_lock
// EN:   status_lock     (standalone leaf; never overlaps another lock on normal paths;
// EN:                    fatal-hook path may acquire status_lock beneath another lock
// EN:                    because status_lock never acquires any other lock).
// RU: lockdbg.h - отладочная проверка порядка внутрипроцессных блокировок (docs/architecture.md
// RU: "Rules for new code", пункт 10 PR 1 / Stage 10). Включается только при `make DEBUG_LOCKS=1`
// RU: (-DGV_LOCK_DEBUG); в релизной сборке сводится к no-op без накладных расходов.
// RU: Проверяемая иерархия блокировок:
// RU:   hit_lock        -> stat_lock
// RU:   checkpoint_lock -> stat_lock
// RU:   sched_lock      -> stat_lock
// RU:   finish_lock     -> checkpoint_lock -> stat_lock
// RU:   status_lock     (автономный лист; в обычных путях не пересекается с другими блокировками;
// RU:                    путь фатального хука может взять status_lock под другой блокировкой,
// RU:                    так как status_lock сам никогда не берёт другие блокировки).
#ifndef SV_LOCKDBG_H
#define SV_LOCKDBG_H

typedef enum {
    GV_LOCK_ANON       = -1,
    GV_LOCK_FINISH     = 0,
    GV_LOCK_HIT        = 1,
    GV_LOCK_CHECKPOINT = 2,
    GV_LOCK_STAT       = 3,
    GV_LOCK_STATUS     = 4,
    GV_LOCK_SCHED      = 5
} GvLockId;

// EN: Pure lock-order predicate shared by runtime enforcement (under GV_LOCK_DEBUG) and the
// EN: deterministic unit tests. Returns 1 if acquiring `id` while holding `held` bitmask is
// EN: permitted, 0 on a lock-order violation or recursive re-lock.
// RU: Чистый предикат порядка блокировок, общий для проверки в рантайме (при GV_LOCK_DEBUG) и
// RU: детерминированных unit-тестов. Возвращает 1, если захват `id` при маске `held` допустим,
// RU: и 0 при нарушении порядка или повторном захвате той же блокировки.
static inline int gv_lock_order_ok(unsigned held, int id, int in_fatal) {
    if (id < 0 || id > GV_LOCK_SCHED) return 1;
    unsigned bit = 1u << (unsigned)id;
    if (held & bit) return 0; // EN: recursive lock forbidden | RU: повторный захват запрещён
    // EN: while status_lock is held, no other lock may ever be acquired
    // RU: пока захвачен status_lock, никакую другую блокировку брать нельзя
    if (held & (1u << GV_LOCK_STATUS)) return 0;
    switch (id) {
        case GV_LOCK_FINISH:
        case GV_LOCK_HIT:
        case GV_LOCK_SCHED:
            return held == 0;
        case GV_LOCK_CHECKPOINT:
            // EN: standalone or nested inside finish_lock only
            // RU: автономно либо только внутри finish_lock
            return (held & ~(1u << GV_LOCK_FINISH)) == 0;
        case GV_LOCK_STAT:
            // EN: innermost: allowed beneath finish_lock, hit_lock, checkpoint_lock, sched_lock
            // RU: самая внутренняя: допустима под finish_lock, hit_lock, checkpoint_lock, sched_lock
            return (held & ~((1u << GV_LOCK_FINISH) | (1u << GV_LOCK_HIT) |
                             (1u << GV_LOCK_CHECKPOINT) | (1u << GV_LOCK_SCHED))) == 0;
        case GV_LOCK_STATUS:
            // EN: standalone on normal paths; fatal-hook leaf acquisition allowed beneath other locks
            // RU: автономна в обычных путях; на пути фатального хука допустим захват под другими
            return in_fatal ? 1 : (held == 0);
        default:
            return 1;
    }
}

static inline const char *gv_lock_name(int id) {
    switch (id) {
        case GV_LOCK_FINISH:     return "finish_lock";
        case GV_LOCK_HIT:        return "hit_lock";
        case GV_LOCK_CHECKPOINT: return "checkpoint_lock";
        case GV_LOCK_STAT:       return "stat_lock";
        case GV_LOCK_STATUS:     return "status_lock";
        case GV_LOCK_SCHED:      return "sched_lock";
        default:                 return "anon_lock";
    }
}

#ifdef GV_LOCK_DEBUG
void gv_lock_enter_fatal(void);
void gv_lock_leave_fatal(void);
unsigned gv_lock_held_mask(void);
#else
#define gv_lock_enter_fatal() ((void)0)
#define gv_lock_leave_fatal() ((void)0)
#define gv_lock_held_mask()   (0u)
#endif

#endif

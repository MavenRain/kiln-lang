#ifndef KILN_OBSERVE_H
#define KILN_OBSERVE_H

/* Reconstruct ownership from the observed transitions. Do not use
   the scheduler's masks as the oracle. Count the initial cut too. */
static unsigned audit_events(const BuildGraph *g, const LiveRun *r)
{
    unsigned i, child = 0, seats = 0, open = 0, closed = 0, failed = 0;
    unsigned hit = 0, peak = 0, child_peak = 0, issued = 0, started = 0, block = 0;
    unsigned owner[BUILD_SLOTS] = {0}, tries[BUILD_SLOTS] = {0};
    unsigned calls[BUILD_SLOTS] = {0}, running = 0, pos = 0;
    unsigned first_failure = BUILD_SLOTS;
    char word[4 * BUILD_SLOTS + 1];
    NEED(r->count <= 8 * population(g->keys));
    for (i = 0; i < r->count; ++i) {
        const RunEvent *e = &r->events[i];
        unsigned key = e->key, bit, seat;
        NEED(key < g->count && g->key[key] == key);
        bit = BIT(key);
        NEED(!((closed | failed | block) & bit));
        if (e->kind == EV_BLOCK) {
            NEED(e->lane == BUILD_SLOTS && !(open & bit) && !e->attempt);
            block |= bit;
        } else {
            NEED(e->lane < g->workers);
            seat = BIT(e->lane);
            if (e->kind == EV_BEGIN) {
                unsigned j;
                NEED(!(open & bit) && !(g->needs[key] & ~closed));
                NEED(!(seats & seat) && (seats & (seat - 1)) == seat - 1);
                NEED(!e->attempt);
                for (j = 0; j < g->count; ++j)
                    if ((g->keys & ~(closed | failed | block | open) & BIT(j)) &&
                        !(g->needs[j] & ~closed))
                        NEED(g->rank[j] > g->rank[key] ||
                             (g->rank[j] == g->rank[key] && j >= key));
                open |= bit;
                seats |= seat;
                owner[e->lane] = key;
                if (r->status == RUN_OK) {
                    unsigned t = pos / 2;
                    NEED(r->trace.start[key] == t && r->trace.done[key] == closed);
                    NEED(r->trace.busy[t + 1] == seats && r->trace.lane[key] == e->lane);
                }
                word[pos++] = '+';
                word[pos++] = '0' + key;
            } else {
                NEED((open & bit) && (seats & seat) && owner[e->lane] == key);
                if (e->kind == EV_OWN) {
                    NEED(!(child & seat) && e->attempt == tries[key] + 1);
                    NEED(++tries[key] <= 2);
                    child |= seat;
                } else if (e->kind == EV_START) {
                    NEED((child & seat) && !(running & seat) && e->attempt == tries[key]);
                    NEED(calls[key] == e->attempt - 1);
                    ++calls[key];
                    ++issued;
                    started |= bit;
                    running |= seat;
                } else if (e->kind == EV_EXIT) {
                    NEED((child & seat) && e->attempt == tries[key]);
                    child &= ~seat;
                    running &= ~seat;
                } else {
                    NEED(!(child & seat) && !e->attempt);
                    if (e->kind == EV_OK) {
                        NEED(r->step[key].status == RUN_OK);
                        NEED(live_outputs(g, r, key));
                        if (r->step[key].reason.kind == WHY_HIT) {
                            NEED(!tries[key]);
                            hit |= bit;
                        } else {
                            NEED(calls[key] && calls[key] == tries[key]);
                        }
                        closed |= bit;
                        if (r->status == RUN_OK) {
                            unsigned t = pos / 2;
                            NEED(r->trace.finish[key] == t && r->trace.busy[t + 1] == (seats ^ seat));
                        }
                        word[pos++] = '-';
                        word[pos++] = '0' + key;
                    } else {
                        NEED(e->kind == EV_FAIL && !live_outputs(g, r, key));
                        NEED(r->step[key].status != RUN_OK);
                        if (!failed)
                            first_failure = key;
                        failed |= bit;
                    }
                    open &= ~bit;
                    seats &= ~seat;
                }
            }
        }
        NEED(e->busy == seats && e->children == child);
        NEED(!(child & ~seats) && population(seats) == population(open));
        NEED(population(seats) <= g->workers && population(child) <= g->workers);
        if (population(seats) > peak)
            peak = population(seats);
        if (population(child) > child_peak)
            child_peak = population(child);
    }
    word[pos] = 0;
    NEED(!open && !child && !seats && !running && !strcmp(word, r->visits));
    NEED((block | closed | failed) == g->keys);
    NEED(r->done == closed && r->failed == failed && r->hits == hit);
    NEED(r->starts == issued && r->executed == started);
    NEED(r->peak == peak && r->child_peak == child_peak);
    NEED(r->first_failure == first_failure);
    if (failed && r->status != RUN_INTERRUPT) {
        NEED(r->status == r->step[first_failure].status);
        NEED(r->error == r->step[first_failure].error);
    }
    for (i = 0; i < g->count; ++i) {
        NEED(calls[i] == r->step[i].starts);
        NEED(r->state[i] == ((closed & BIT(i)) ? COMPLETED :
                             (failed & BIT(i)) ? FAILED : NOT_RUN));
        if (g->key[i] != i)
            NEED(live_outputs(g, r, i) == live_outputs(g, r, g->key[i]));
        if (block & BIT(i))
            NEED(r->step[i].status == RUN_BLOCKED && !live_outputs(g, r, i));
        if (closed & BIT(i)) {
            NEED(r->trace.trace.seen[i] == g->needs[i] || r->status != RUN_OK);
            NEED(r->step[i].reason.kind != WHY_PENDING);
        }
    }
    if (r->status == RUN_OK) {
        NEED(r->trace.trace.starts == g->keys && r->trace.trace.finishes == g->keys);
        NEED(r->trace.peak == peak);
    }
    return r->count + 1;
}

#endif

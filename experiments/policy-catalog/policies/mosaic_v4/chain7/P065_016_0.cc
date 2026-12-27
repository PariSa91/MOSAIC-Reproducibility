#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define DELTA_BINS 16
#define GRAMMAR_CONTEXTS 272
#define BRANCHES_PER_CONTEXT 4
#define TRAJECTORY_HAZARD_EVENTS 24

static uint8_t transition_count[GRAMMAR_CONTEXTS][DELTA_BINS];
static uint8_t trajectory_evidence[LLC_SETS][LLC_WAYS];
static uint8_t wb_hazard[LLC_SETS][LLC_WAYS];
static uint64_t wb_stamp[LLC_SETS][LLC_WAYS];
static uint8_t set_cursor[LLC_SETS];

static uint64_t last_demand_line;
static uint8_t previous_delta;
static uint8_t older_delta;
static uint8_t history_length;
static uint64_t demand_transitions;
static uint64_t nonwriteback_events;

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static uint32_t delta_bin(int64_t delta)
{
    const uint64_t magnitude = delta < 0 ? (uint64_t)(-(delta + 1)) + 1 : (uint64_t)delta;
    uint32_t band;
    if (magnitude <= 1) band = 0;
    else if (magnitude == 2) band = 1;
    else if (magnitude <= 4) band = 2;
    else if (magnitude <= 8) band = 3;
    else if (magnitude <= 16) band = 4;
    else if (magnitude <= 32) band = 5;
    else if (magnitude <= 64) band = 6;
    else band = 7;
    return band + (delta < 0 ? 8U : 0U);
}

static int32_t bin_center(uint32_t bin)
{
    static const int32_t centers[8] = {1, 2, 4, 7, 14, 28, 56, 112};
    const int32_t value = centers[bin & 7U];
    return (bin & 8U) ? -value : value;
}

static uint32_t bin_radius(uint32_t bin)
{
    static const uint8_t radii[8] = {0, 0, 1, 2, 4, 8, 16, 32};
    return radii[bin & 7U];
}

static uint32_t context_index(uint8_t count, uint8_t older, uint8_t previous)
{
    if (count >= 2)
        return (uint32_t)older * DELTA_BINS + previous;
    if (count == 1)
        return 256U + previous;
    return 271U;
}

static void train_transition(uint32_t context, uint32_t bin)
{
    uint8_t &counter = transition_count[context][bin];
    if (counter < 31)
        ++counter;

    ++demand_transitions;
    if ((demand_transitions & 65535ULL) == 0) {
        for (uint32_t c = 0; c < GRAMMAR_CONTEXTS; ++c)
            for (uint32_t b = 0; b < DELTA_BINS; ++b)
                transition_count[c][b] >>= 1;
    }
}

static void top_branches(uint32_t context, uint8_t bins[BRANCHES_PER_CONTEXT],
                         uint16_t probabilities[BRANCHES_PER_CONTEXT], uint32_t &count)
{
    uint32_t total = 0;
    for (uint32_t b = 0; b < DELTA_BINS; ++b)
        total += transition_count[context][b];

    count = 0;
    if (total == 0)
        return;

    for (uint32_t slot = 0; slot < BRANCHES_PER_CONTEXT; ++slot) {
        uint32_t best_bin = DELTA_BINS;
        uint32_t best_count = 0;
        for (uint32_t b = 0; b < DELTA_BINS; ++b) {
            bool already_selected = false;
            for (uint32_t j = 0; j < count; ++j)
                if (bins[j] == b)
                    already_selected = true;
            if (!already_selected && transition_count[context][b] > best_count) {
                best_count = transition_count[context][b];
                best_bin = b;
            }
        }
        if (best_bin == DELTA_BINS || best_count == 0)
            break;
        bins[count] = (uint8_t)best_bin;
        uint32_t p = (best_count * 256U) / total;
        if (p == 0)
            p = 1;
        probabilities[count] = (uint16_t)p;
        ++count;
    }
}

struct TrajectoryPath {
    int64_t offset;
    uint32_t radius;
    uint16_t probability;
    uint8_t older;
    uint8_t previous;
    uint8_t history;
};

static uint32_t trajectory_score(int64_t candidate_offset)
{
    TrajectoryPath paths[64];
    paths[0].offset = 0;
    paths[0].radius = 0;
    paths[0].probability = 256;
    paths[0].older = older_delta;
    paths[0].previous = previous_delta;
    paths[0].history = history_length;
    uint32_t path_count = 1;
    uint32_t best[3] = {0, 0, 0};

    for (uint32_t depth = 0; depth < 3; ++depth) {
        TrajectoryPath next_paths[64];
        uint32_t next_count = 0;
        for (uint32_t i = 0; i < path_count; ++i) {
            const uint32_t context = context_index(paths[i].history, paths[i].older,
                                                   paths[i].previous);
            uint8_t bins[BRANCHES_PER_CONTEXT];
            uint16_t probs[BRANCHES_PER_CONTEXT];
            uint32_t branches = 0;
            top_branches(context, bins, probs, branches);
            for (uint32_t j = 0; j < branches && next_count < 64; ++j) {
                TrajectoryPath &p = next_paths[next_count++];
                p.offset = paths[i].offset + bin_center(bins[j]);
                p.radius = paths[i].radius + bin_radius(bins[j]);
                p.probability = (uint16_t)(((uint32_t)paths[i].probability * probs[j]) / 256U);
                if (p.probability == 0)
                    p.probability = 1;
                p.older = paths[i].previous;
                p.previous = bins[j];
                p.history = paths[i].history < 2 ? (uint8_t)(paths[i].history + 1) : 2;

                int64_t difference = candidate_offset - p.offset;
                if (difference < 0)
                    difference = -difference;
                const uint64_t tolerance = p.radius + 1;
                if ((uint64_t)difference <= tolerance) {
                    uint32_t value = ((uint32_t)p.probability * 256U) /
                                     (256U + p.radius * 8U);
                    if (value > best[depth])
                        best[depth] = value;
                }
            }
        }
        path_count = next_count;
        for (uint32_t i = 0; i < path_count; ++i)
            paths[i] = next_paths[i];
        if (path_count == 0)
            break;
    }

    return best[0] * 4U + best[1] * 3U + best[2] * 2U;
}

static uint64_t tie_value(uint64_t line, uint32_t set, uint32_t way, uint8_t cursor)
{
    uint64_t x = line ^ ((uint64_t)set << 32) ^ ((uint64_t)way << 16) ^ cursor;
    return mix64(x + 0x9e3779b97f4a7c15ULL);
}

void InitReplacementState()
{
    for (uint32_t c = 0; c < GRAMMAR_CONTEXTS; ++c)
        for (uint32_t b = 0; b < DELTA_BINS; ++b)
            transition_count[c][b] = 0;

    for (uint32_t s = 0; s < LLC_SETS; ++s) {
        set_cursor[s] = 0;
        for (uint32_t w = 0; w < LLC_WAYS; ++w) {
            trajectory_evidence[s][w] = 0;
            wb_hazard[s][w] = 0;
            wb_stamp[s][w] = 0;
        }
    }

    last_demand_line = 0;
    previous_delta = 0;
    older_delta = 0;
    history_length = 0;
    demand_transitions = 0;
    nonwriteback_events = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t s = set % LLC_SETS;
    bool has_safe_candidate = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const bool hazard = wb_hazard[s][way] &&
            (nonwriteback_events - wb_stamp[s][way] < TRAJECTORY_HAZARD_EVENTS);
        if (!hazard)
            has_safe_candidate = true;
    }

    uint32_t best_way = 0;
    uint32_t best_score = 0;
    uint64_t best_tie = UINT64_MAX;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const bool hazard = wb_hazard[s][way] &&
            (nonwriteback_events - wb_stamp[s][way] < TRAJECTORY_HAZARD_EVENTS);
        if (has_safe_candidate && hazard)
            continue;

        const uint64_t line = current_set[way].full_addr >> 6;
        int64_t offset = 0;
        if (history_length != 0) {
            if (line >= last_demand_line) {
                const uint64_t d = line - last_demand_line;
                offset = d > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)d;
            } else {
                const uint64_t d = last_demand_line - line;
                offset = d > (uint64_t)INT64_MAX ? INT64_MIN : -(int64_t)d;
            }
        }
        const uint32_t score = trajectory_score(offset) +
                               (uint32_t)trajectory_evidence[s][way] * 24U;
        const uint64_t tie = tie_value(line, s, way, set_cursor[s]);
        if (score > best_score || (score == best_score && tie < best_tie)) {
            best_way = way;
            best_score = score;
            best_tie = tie;
        }
    }

    ++set_cursor[s];
    return best_way;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    const uint32_t s = set % LLC_SETS;
    if (type != WRITEBACK)
        ++nonwriteback_events;

    const bool demand = (type == LOAD || type == RFO);
    bool predicted = false;
    uint32_t prior_context = 271U;
    uint32_t observed_bin = 0;

    if (demand) {
        const uint64_t line = paddr >> 6;
        if (history_length != 0) {
            int64_t delta;
            if (line >= last_demand_line) {
                const uint64_t d = line - last_demand_line;
                delta = d > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)d;
            } else {
                const uint64_t d = last_demand_line - line;
                delta = d > (uint64_t)INT64_MAX ? INT64_MIN : -(int64_t)d;
            }
            observed_bin = delta_bin(delta);
            prior_context = context_index(history_length, older_delta, previous_delta);
            uint32_t total = 0;
            for (uint32_t b = 0; b < DELTA_BINS; ++b)
                total += transition_count[prior_context][b];
            const uint32_t observed = transition_count[prior_context][observed_bin];
            predicted = total >= 3 && observed >= 2 && observed * 4U >= total;

            if (way < LLC_WAYS) {
                if (hit) {
                    if (predicted) {
                        if (trajectory_evidence[s][way] < 7)
                            ++trajectory_evidence[s][way];
                    } else if (trajectory_evidence[s][way] != 0) {
                        --trajectory_evidence[s][way];
                    }
                } else {
                    trajectory_evidence[s][way] = predicted ? 1 : 0;
                }
            }

            train_transition(prior_context, observed_bin);
            older_delta = previous_delta;
            previous_delta = (uint8_t)observed_bin;
            if (history_length < 2)
                ++history_length;
        } else if (way < LLC_WAYS && !hit) {
            trajectory_evidence[s][way] = 0;
        }
        last_demand_line = line;
        if (way < LLC_WAYS && hit)
            wb_hazard[s][way] = 0;
    }

    if (type == WRITEBACK && hit && way < LLC_WAYS) {
        wb_hazard[s][way] = 1;
        wb_stamp[s][way] = nonwriteback_events;
    }

    if (way < LLC_WAYS && !hit) {
        wb_hazard[s][way] = 0;
        wb_stamp[s][way] = 0;
        if (!demand)
            trajectory_evidence[s][way] = 0;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}
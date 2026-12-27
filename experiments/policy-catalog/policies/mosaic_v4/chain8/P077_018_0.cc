#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define CONTEXT_WEIGHT 2
#define AGE_WEIGHT 1
#define CONVERTED_LINE_BONUS 5
#define GRAPH_DECAY_INTERVAL 32768

// Packed metadata: context (2 bits/line), grace (1 bit/line),
// demand/writeback history (2 bits/line), and coarse recency (2 bits/line).
static uint8_t line_context[LLC_SETS * LLC_WAYS / 4];
static uint8_t line_grace[LLC_SETS * LLC_WAYS / 8];
static uint8_t line_history[LLC_SETS * LLC_WAYS / 4];
static uint8_t recency_rank[LLC_SETS * LLC_WAYS / 4];

// Four context-conditioned 64 x 64 graphs with two-bit directed counters.
static uint8_t context_graph[4 * 4096 / 4];
static uint8_t recent_sectors[8];
static uint8_t recent_count;
static uint8_t recent_next;
static uint64_t previous_demand_line;
static uint8_t have_previous_demand;
static uint8_t current_context;
static uint32_t demand_events;
static uint32_t tie_cursor;

static uint8_t packed2_get(const uint8_t *array, uint32_t index)
{
    uint32_t shift = (index & 3U) * 2U;
    return (uint8_t)((array[index >> 2] >> shift) & 0x03U);
}

static void packed2_set(uint8_t *array, uint32_t index, uint8_t value)
{
    uint32_t shift = (index & 3U) * 2U;
    uint8_t mask = (uint8_t)(0x03U << shift);
    array[index >> 2] = (uint8_t)((array[index >> 2] & (uint8_t)~mask) |
                                  ((value & 0x03U) << shift));
}

static uint8_t context_get(uint32_t line)
{
    return packed2_get(line_context, line);
}

static void context_set(uint32_t line, uint8_t value)
{
    packed2_set(line_context, line, value);
}

static uint8_t history_get(uint32_t line)
{
    return packed2_get(line_history, line);
}

static void history_set(uint32_t line, uint8_t value)
{
    packed2_set(line_history, line, value);
}

static uint8_t grace_get(uint32_t line)
{
    uint32_t shift = line & 7U;
    return (uint8_t)((line_grace[line >> 3] >> shift) & 0x01U);
}

static void grace_set(uint32_t line, uint8_t value)
{
    uint32_t shift = line & 7U;
    uint8_t mask = (uint8_t)(1U << shift);
    line_grace[line >> 3] = (uint8_t)((line_grace[line >> 3] & (uint8_t)~mask) |
                                      ((value & 0x01U) << shift));
}

static uint8_t graph_get(uint32_t context, uint32_t from, uint32_t to)
{
    uint32_t index = context * 4096U + from * 64U + to;
    return packed2_get(context_graph, index);
}

static void graph_increment(uint32_t context, uint32_t from, uint32_t to)
{
    if (from == to)
        return;

    uint32_t index = context * 4096U + from * 64U + to;
    uint8_t value = packed2_get(context_graph, index);
    if (value < 3U)
        packed2_set(context_graph, index, (uint8_t)(value + 1U));
}

static uint8_t classify_demand(uint64_t line_address)
{
    uint8_t context;
    if (!have_previous_demand) {
        context = 0;
        have_previous_demand = 1;
    } else {
        uint64_t distance = (line_address >= previous_demand_line)
                          ? line_address - previous_demand_line
                          : previous_demand_line - line_address;
        if (distance == 0)
            context = 0;
        else if (distance <= 4)
            context = 1;
        else if (distance <= 32)
            context = 2;
        else
            context = 3;
    }

    previous_demand_line = line_address;
    current_context = context;
    return context;
}

static void decay_graph(void)
{
    // Each two-bit counter is halved independently.
    for (uint32_t i = 0; i < sizeof(context_graph); i++)
        context_graph[i] = (uint8_t)((context_graph[i] & 0xAAU) >> 1);
}

static void observe_demand_sector(uint32_t sector, uint32_t context)
{
    uint64_t seen = 0;
    for (uint32_t i = 0; i < recent_count; i++) {
        uint32_t pos = (recent_next + 8U - recent_count + i) & 7U;
        uint32_t other = recent_sectors[pos];
        uint64_t bit = 1ULL << other;
        if (other != sector && (seen & bit) == 0) {
            graph_increment(context, sector, other);
            graph_increment(context, other, sector);
            seen |= bit;
        }
    }

    recent_sectors[recent_next] = (uint8_t)sector;
    recent_next = (uint8_t)((recent_next + 1U) & 7U);
    if (recent_count < 8U)
        recent_count++;

    demand_events++;
    if (demand_events >= GRAPH_DECAY_INTERVAL) {
        decay_graph();
        demand_events = 0;
    }
}

static uint32_t top_four_support(uint32_t sector, uint32_t context, uint8_t pooled)
{
    uint32_t top[4] = {0, 0, 0, 0};

    for (uint32_t other = 0; other < 64U; other++) {
        if (other == sector)
            continue;

        uint32_t value = 0;
        if (pooled) {
            for (uint32_t c = 0; c < 4U; c++)
                value += graph_get(c, sector, other);
        } else {
            value = graph_get(context, sector, other);
        }

        if (value <= top[3])
            continue;
        top[3] = value;
        for (int32_t pos = 3; pos > 0 && top[pos] > top[pos - 1]; pos--) {
            uint32_t tmp = top[pos];
            top[pos] = top[pos - 1];
            top[pos - 1] = tmp;
        }
    }

    return top[0] + top[1] + top[2] + top[3];
}

static void update_recency(uint32_t set, uint32_t way, uint8_t is_fill)
{
    uint32_t line = set * LLC_WAYS + way;
    uint8_t old_rank = packed2_get(recency_rank, line);

    for (uint32_t other = 0; other < LLC_WAYS; other++) {
        if (other == way)
            continue;
        uint32_t other_line = set * LLC_WAYS + other;
        uint8_t rank = packed2_get(recency_rank, other_line);
        uint8_t promote = is_fill ? (uint8_t)(rank < 3U) : (uint8_t)(rank < old_rank);
        if (promote && rank < 3U)
            packed2_set(recency_rank, other_line, (uint8_t)(rank + 1U));
    }
    packed2_set(recency_rank, line, 0);
}

void InitReplacementState()
{
    cout << "Initialize Context-Conditioned Sector Affinity replacement state" << endl;

    for (uint32_t i = 0; i < sizeof(line_context); i++)
        line_context[i] = 0;
    for (uint32_t i = 0; i < sizeof(line_grace); i++)
        line_grace[i] = 0;
    for (uint32_t i = 0; i < sizeof(line_history); i++)
        line_history[i] = 0;
    for (uint32_t i = 0; i < sizeof(recency_rank); i++)
        recency_rank[i] = 0xFFU;
    for (uint32_t i = 0; i < sizeof(context_graph); i++)
        context_graph[i] = 0;
    for (uint32_t i = 0; i < 8U; i++)
        recent_sectors[i] = 0;

    recent_count = 0;
    recent_next = 0;
    previous_demand_line = 0;
    have_previous_demand = 0;
    current_context = 0;
    demand_events = 0;
    tie_cursor = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid)
            return way;
    }

    uint8_t has_unprotected = 0;
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t line = set * LLC_WAYS + way;
        if (!grace_get(line))
            has_unprotected = 1;
    }

    uint32_t victim = 0;
    int32_t lowest_score = 0x7FFFFFFF;
    uint32_t start = tie_cursor & (LLC_WAYS - 1U);

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & (LLC_WAYS - 1U);
        uint32_t line = set * LLC_WAYS + way;
        if (has_unprotected && grace_get(line))
            continue;

        uint32_t sector = (uint32_t)((current_set[way].full_addr >> 6) & 0x3FU);
        uint32_t context = context_get(line);
        uint32_t pooled = top_four_support(sector, context, 1);
        uint32_t conditioned = top_four_support(sector, context, 0);
        uint32_t rank = packed2_get(recency_rank, line);
        uint32_t history = history_get(line);

        int32_t score = (int32_t)pooled + CONTEXT_WEIGHT * (int32_t)conditioned;
        score += AGE_WEIGHT * (int32_t)(3U - rank);
        if ((history & 0x03U) == 0x03U)
            score += CONVERTED_LINE_BONUS;

        if (score < lowest_score) {
            lowest_score = score;
            victim = way;
        }
    }

    tie_cursor = (tie_cursor + 1U) & 0x0FU;

    // A writeback's one-decision grace expires after this replacement choice.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t line = set * LLC_WAYS + way;
        if (grace_get(line))
            grace_set(line, 0);
    }

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    uint8_t demand_access = (uint8_t)(type == LOAD || type == RFO);
    uint8_t access_context = current_context;

    if (demand_access) {
        uint64_t line_address = paddr >> 6;
        access_context = classify_demand(line_address);
        observe_demand_sector((uint32_t)(line_address & 0x3FU), access_context);
    }

    if (way >= LLC_WAYS)
        return;

    uint32_t line = set * LLC_WAYS + way;
    if (!hit) {
        uint8_t history = 0;
        if (demand_access)
            history |= 0x01U;
        if (type == WRITEBACK)
            history |= 0x02U;
        history_set(line, history);
        context_set(line, access_context);
        grace_set(line, (uint8_t)(type == WRITEBACK));
        update_recency(set, way, 1);
        return;
    }

    uint8_t history = history_get(line);
    if (demand_access) {
        history |= 0x01U;
        context_set(line, access_context);
    }
    if (type == WRITEBACK) {
        history |= 0x02U;
        grace_set(line, 1);
    }
    history_set(line, history);
    update_recency(set, way, 0);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}
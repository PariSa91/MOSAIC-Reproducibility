#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>
#include <pybind11/pybind11.h>
#include "mem/cache/prefetch/stride.hh"
#include "params/StridePrefetcher.hh"

namespace py = pybind11;
namespace gem5::prefetch {

/** Compare a withheld near line against a line nominated by stock stride. */
class PairedStride : public Stride
{
    struct Trial {
        Addr pc = 0, nearLine = 0, farLine = 0;
        uint64_t born = 0;
        int credit = 0;
        unsigned resolved = 0;
        bool valid = false, live = false;
    };
    struct Counts {
        uint64_t events = 0, pairs = 0, nearFirst = 0, farFirst = 0;
        uint64_t expired = 0, substitutes = 0, alreadyAvailable = 0;
        uint64_t redundantStock = 0, sampledWhileOutstanding = 0;
    } stats;
    std::array<Trial, 128> history{};
    uint64_t event = 0;
    const int mode, threshold;
    const unsigned horizon, minimumVotes;
    const bool checkOccupancy, replaceFirst;

  public:
    PairedStride(const StridePrefetcherParams &p, int mode, int threshold,
                 unsigned horizon, unsigned minimumVotes, bool checkOccupancy,
                 bool replaceFirst)
        : Stride(p), mode(mode), threshold(threshold), horizon(horizon),
          minimumVotes(minimumVotes), checkOccupancy(checkOccupancy),
          replaceFirst(replaceFirst)
    {
        if (p.use_virtual_addresses || mode < 0 || mode > 5 || !horizon ||
            !minimumVotes || threshold < 1 || threshold > 7)
            throw std::invalid_argument("Paired stride requires physical addresses and bounded settings");
    }

    void calculatePrefetch(const PrefetchInfo &info,
                           std::vector<AddrPriority> &addresses,
                           const CacheAccessor &cache) override
    {
        Stride::calculatePrefetch(info, addresses, cache);
        if (!mode || !info.hasPC() || info.isWrite())
            return;
        ++stats.events;
        ++event;
        const Addr pc = info.getPC();
        Trial &trial = history[(pc ^ (pc >> 7)) & (history.size() - 1)];
        if (!trial.valid || trial.pc != pc) {
            if (trial.live)
                ++stats.expired;
            trial = Trial{};
            trial.valid = true;
            trial.pc = pc;
        }
        const Addr line = blockAddress(info.getAddr());
        if (trial.live) {
            if (event - trial.born > horizon) {
                trial.live = false;
                if (mode == 3)
                    trial.credit += (trial.credit < 0) - (trial.credit > 0);
                ++stats.expired;
            } else if (line == trial.nearLine || line == trial.farLine) {
                const bool near = line == trial.nearLine;
                trial.credit = std::clamp(trial.credit + (near ? 1 : -1), -7, 7);
                trial.resolved = std::min(trial.resolved + 1, 255U);
                trial.live = false;
                ++(near ? stats.nearFirst : stats.farFirst);
            }
        }
        if (addresses.size() != 2)
            return;
        const int64_t stride = static_cast<int64_t>(addresses[1].first) -
            static_cast<int64_t>(addresses[0].first);
        if (!stride || stride < -4096 || stride > 4096)
            return;
        const auto target = static_cast<int64_t>(line) + stride;
        if (target < 0)
            return;
        const Addr nearLine = static_cast<Addr>(target);
        const size_t slot = replaceFirst ? 0 : 1;
        const Addr farLine = addresses[slot].first;
        if (!samePage(line, nearLine) || !samePage(line, farLine) ||
            nearLine == addresses[0].first || nearLine == addresses[1].first)
            return;
        const bool secure = info.isSecure();
        const bool farPending = cache.inMissQueue(farLine, secure);
        const bool farResident = cache.inCache(farLine, secure);
        stats.redundantStock += farPending || farResident;
        const bool useNear = mode == 4 || ((mode == 2 || mode == 5) && farPending) ||
            (mode <= 3 && trial.resolved >= minimumVotes && trial.credit >= threshold &&
             (!checkOccupancy || farPending || farResident));
        if (useNear) {
            if (!cache.inCache(nearLine, secure) && !cache.inMissQueue(nearLine, secure)) {
                addresses[slot].first = nearLine;
                ++stats.substitutes;
            } else {
                ++stats.alreadyAvailable;
            }
        }
        if (!trial.live) {
            trial.nearLine = nearLine;
            trial.farLine = farLine;
            trial.born = event;
            trial.live = true;
            ++stats.pairs;
            stats.sampledWhileOutstanding += farPending;
        }
    }

    py::dict counts() const
    {
        py::dict d;
        d["events"] = stats.events; d["pairs"] = stats.pairs;
        d["near_first"] = stats.nearFirst; d["far_first"] = stats.farFirst;
        d["expired"] = stats.expired; d["substitutes"] = stats.substitutes;
        d["available"] = stats.alreadyAvailable; d["redundant_stock"] = stats.redundantStock;
        d["pairs_while_outstanding"] = stats.sampledWhileOutstanding;
        return d;
    }

    void resetCounts() { stats = Counts{}; }
};
}

PYBIND11_MODULE(_paired_stride, m)
{
    using gem5::prefetch::PairedStride;
    using gem5::prefetch::Stride;
    using gem5::StridePrefetcherParams;
    m.def("create", [](const StridePrefetcherParams &p, int mode, int threshold,
                        unsigned horizon, unsigned votes, bool occupancy, bool first) -> Stride * {
        return new PairedStride(p, mode, threshold, horizon, votes, occupancy, first);
    }, py::return_value_policy::reference);
    m.def("counts", [](const Stride &p) { return dynamic_cast<const PairedStride &>(p).counts(); });
    m.def("reset_counts", [](Stride &p) { dynamic_cast<PairedStride &>(p).resetCounts(); });
}

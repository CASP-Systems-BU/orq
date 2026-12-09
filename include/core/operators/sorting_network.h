#pragma once

#include <algorithm>
#include <bit>
#include <type_traits>
#include <utility>
#include <vector>

#include "sorting.h"

namespace orq::operators {

namespace pairwise {
    /**
     * @brief Defines a single round of the pairwise sorting network.
     *
     * Vectorized comparisons start at `start_left` and `start_right`, and occur in chunks of size
     * `step`.
     *
     */
    struct PairwiseRound {
        size_t start_left;
        size_t start_right;
        size_t step;
    };

    /**
     * @brief Generate a list of comparison operations for the pairwise sorting network. Each round
     * consists of a series of (sliced) alternating subset references. Works with non-power-of-two
     * inputs.
     *
     * @param n_ input size
     * @return std::vector<PairwiseRound>
     */
    std::vector<PairwiseRound> pw_comparisons(size_t n_) {
        auto n_pow_2 = 1 << std::bit_width(n_ - 1);

        std::vector<PairwiseRound> cmp;
        // depth is ~ log squared
        // this doesn't need to be exact; just a performance optimization
        cmp.reserve(n_pow_2 * (n_pow_2 + 1) / 2);

        // First half of the network
        for (size_t a = 1; a < n_pow_2; a <<= 1) {
            if (a < n_) {
                cmp.push_back({.start_left = 0, .start_right = a, .step = a});
            }
        }

        // Second half of the network (merge)
        for (size_t a = n_pow_2 >> 2, e = 1; a > 0 && e < n_pow_2; a >>= 1, e = 2 * e + 1) {
            for (size_t d = e; d > 0; d >>= 1) {
                size_t start_left = a;
                size_t start_right = (d + 1) * a;
                if (start_right < n_) {
                    cmp.push_back(
                        {.start_left = start_left, .start_right = start_right, .step = a});
                }
            }
        }
        return cmp;
    }

}  // namespace pairwise

/**
 * @brief Parent class for sorting networks. Mirrors `PrefixNetwork`: a level is a pair of aliased
 * views, and the same network is applied to boolean or arithmetic columns.
 *
 * Subclasses implement `_level`, `level_size`, and `depth`. Iteration yields
 * `{level_size, level_fn}`, and `level_fn` rewraps the views as the caller's `ASharedVector` or
 * `BSharedVector`.
 *
 * Comparators are ascending compare-exchanges. `SortOrder` is applied by `compare_rows`, not by
 * the wiring. A subclass that needs a descending comparator swaps the two views.
 *
 * @tparam T share type
 * @tparam E share container type
 */
template <typename T, typename E>
class SortingNetwork {
   private:
    using _S_t = SharedVector<T, E>;

   protected:
    size_t n;

    /**
     * @brief Views of `input` for the two sides of level `i`. Both have length `level_size(i)`
     * and alias `input`, so writes pass through to the parent column.
     */
    virtual std::pair<_S_t, _S_t> _level(int i, _S_t& input) const = 0;

    /**
     * @brief Rewrap a level's views as `ShVec_t` (`ASharedVector` or `BSharedVector`).
     */
    template <typename ShVec_t>
    std::pair<ShVec_t, ShVec_t> level(int i, ShVec_t& input) const {
        assert(0 <= i && i < depth());
        auto [a, b] = _level(i, input);
        return {ShVec_t(a.vector), ShVec_t(b.vector)};
    }

    virtual size_t level_size(int i) const = 0;

    virtual int depth() const = 0;

    struct LevelFn {
        const SortingNetwork* parent;
        int i;

        template <typename ShVec_t>
        auto operator()(ShVec_t& v) const {
            return parent->level(i, v);
        }
    };

    struct Level {
        size_t size;
        LevelFn f;
    };

    struct it {
        int idx;
        const SortingNetwork* parent;

        bool operator!=(const it& other) const { return idx != other.idx; }

        void operator++() { idx++; }

        Level operator*() const { return {parent->level_size(idx), LevelFn{parent, idx}}; }
    };

   public:
    explicit SortingNetwork(size_t _n) : n(_n) {}

    virtual ~SortingNetwork() = default;

    it begin() const { return {0, this}; }
    it end() const { return {depth(), this}; }
};

/**
 * @brief Parberry's pairwise sorting network. Defined for every input length.
 *
 * Partner distances run from 1 up through the largest power of two below `n`, and the merge
 * layers follow. Same size as Batcher odd-even but slightly different comparison flow.
 *
 * The round list is `pairwise::pw_comparisons`. Each level is the same sliced alternating pair
 * the previous pairwise sorter applied directly.
 *
 * I. Parberry, "The Pairwise Sorting Network", Parallel Processing Letters 2(2–3):205–211, 1992.
 */
template <typename T, typename E>
class PairwiseNetwork : public SortingNetwork<T, E> {
    using _S_t = SharedVector<T, E>;

    std::vector<pairwise::PairwiseRound> rounds;

    static _S_t alternating(_S_t& input, size_t start, size_t end, size_t step) {
        auto sliced = input.slice(start, end);
        return _S_t(sliced.vector.alternating_subset_reference(step), input.encoding);
    }

    std::pair<_S_t, _S_t> _level(int i, _S_t& input) const override {
        const auto& r = rounds[i];
        auto delta = r.start_right - r.start_left;
        auto x = alternating(input, r.start_left, input.size() - delta, r.step);
        auto y = alternating(input, r.start_right, input.size(), r.step);
        assert(x.size() == y.size());
        return {x, y};
    }

    size_t level_size(int i) const override {
        const auto& r = rounds[i];
        size_t len = this->n - r.start_right;
        size_t step = r.step;
        return (len / (2 * step)) * step + std::min(step, len % (2 * step));
    }

    int depth() const override { return static_cast<int>(rounds.size()); }

   public:
    explicit PairwiseNetwork(size_t _n)
        : SortingNetwork<T, E>(_n), rounds(pairwise::pw_comparisons(_n)) {}
};

/**
 * @brief Power-of-two bitonic sorter.
 *
 * Round `i` has `i + 1` stages. Stage `(i, j)` compares `alternating_subset_reference(spacing)`
 * with `slice(spacing).alternating_subset_reference(spacing)`, `spacing = 1 << (i - j)`. The
 * first stage of each round (`j == 0`) reverses the right view's values, which is the backward
 * half of the bitonic merge.
 */
template <typename T, typename E>
class BitonicNetwork : public SortingNetwork<T, E> {
    using _S_t = SharedVector<T, E>;

    int rounds() const { return std::bit_width(this->n) - 1; }

    // Flat index -> (round, stage). Stage counts are 1, 2, 3, ... so the prefix is triangular.
    void locate(int idx, int& round, int& stage) const {
        round = 0;
        while ((round + 1) * (round + 2) / 2 <= idx) {
            round++;
        }
        stage = idx - round * (round + 1) / 2;
    }

    std::pair<_S_t, _S_t> _level(int i, _S_t& input) const override {
        int round, stage;
        locate(i, round, stage);
        const size_t spacing = size_t{1} << (round - stage);

        _S_t x(input.vector.alternating_subset_reference(spacing), input.encoding);
        auto sliced = input.slice(spacing);
        _S_t y(sliced.vector.alternating_subset_reference(spacing), input.encoding);
        if (stage == 0) {
            y.reverse();
        }
        assert(x.size() == y.size());
        return {x, y};
    }

    size_t level_size(int) const override { return this->n / 2; }

    int depth() const override {
        int r = rounds();
        return r * (r + 1) / 2;
    }

   public:
    explicit BitonicNetwork(size_t _n) : SortingNetwork<T, E>(_n) { ASSERT_POWER_OF_TWO(_n); }
};

/**
 * @brief Lang's bitonic sorter for arbitrary lengths.
 *
 * Sort the two halves in opposite directions, then merge. The merge compares each position with
 * the position `m` slots ahead, where `m` is the greatest power of two strictly less than the
 * block length, and recurses on the two pieces. Subnetworks that do not share elements are zipped
 * into one level, so the depth on `n = 2^k` is the usual `k(k + 1) / 2`.
 *
 * Every comparator is forward. A descending block swaps the two views, so one ascending
 * compare-exchange still implements it. On powers of two this is a bitonic schedule, distinct
 * from `BitonicNetwork` (which reverses one side of each merge).
 *
 * H.W. Lang, "Bitonic sorting network for n not a power of 2".
 * https://hwlang.de/algorithmen/sortieren/bitonic/oddn.htm
 */
template <typename T, typename E>
class ForwardBitonicNetwork : public SortingNetwork<T, E> {
    using _S_t = SharedVector<T, E>;

    struct Block {
        size_t lo;
        size_t count;
        size_t distance;
        bool ascending;
    };

    using LevelBlocks = std::vector<Block>;
    using Schedule = std::vector<LevelBlocks>;

    Schedule schedule;

    static Schedule zip_schedules(Schedule a, Schedule b) {
        if (a.size() < b.size()) {
            a.resize(b.size());
        }
        for (size_t i = 0; i < b.size(); ++i) {
            a[i].insert(a[i].end(), b[i].begin(), b[i].end());
        }
        return a;
    }

    static Schedule merge_schedule(size_t lo, size_t len, bool ascending) {
        if (len <= 1) {
            return {};
        }
        size_t m = size_t{1} << (std::bit_width(len - 1) - 1);
        Schedule sched(1);
        sched[0].push_back(Block{lo, len - m, m, ascending});
        auto rest = zip_schedules(merge_schedule(lo, m, ascending),
                                  merge_schedule(lo + m, len - m, ascending));
        sched.insert(sched.end(), rest.begin(), rest.end());
        return sched;
    }

    static Schedule sort_schedule(size_t lo, size_t len, bool ascending) {
        if (len <= 1) {
            return {};
        }
        size_t mid = len / 2;
        auto sched = zip_schedules(sort_schedule(lo, mid, !ascending),
                                   sort_schedule(lo + mid, len - mid, ascending));
        auto merged = merge_schedule(lo, len, ascending);
        sched.insert(sched.end(), merged.begin(), merged.end());
        return sched;
    }

    static _S_t mapped(_S_t& input, const std::vector<size_t>& idx) {
        return _S_t(input.vector.mapping_reference(idx), input.encoding);
    }

    std::pair<_S_t, _S_t> _level(int i, _S_t& input) const override {
        std::vector<size_t> left;
        std::vector<size_t> right;
        left.reserve(level_size(i));
        right.reserve(level_size(i));
        for (const auto& block : schedule[i]) {
            for (size_t k = 0; k < block.count; ++k) {
                size_t a = block.lo + k;
                size_t b = block.lo + block.distance + k;
                if (block.ascending) {
                    left.push_back(a);
                    right.push_back(b);
                } else {
                    left.push_back(b);
                    right.push_back(a);
                }
            }
        }
        auto x = mapped(input, left);
        auto y = mapped(input, right);
        assert(x.size() == y.size());
        return {x, y};
    }

    size_t level_size(int i) const override {
        size_t total = 0;
        for (const auto& block : schedule[i]) {
            total += block.count;
        }
        return total;
    }

    int depth() const override { return static_cast<int>(schedule.size()); }

   public:
    explicit ForwardBitonicNetwork(size_t _n)
        : SortingNetwork<T, E>(_n), schedule(sort_schedule(0, _n, true)) {}
};

/**
 * @brief Apply one sorting network to keys and to arithmetic and boolean payloads.
 *
 * Each level compares the key views, swaps those keys, then swaps payload columns with the same
 * control bits. Arithmetic columns are swapped in the arithmetic domain.
 */
template <typename Net, typename KeyT, typename ADataT, typename BDataT = KeyT>
void network_sort(const Net& net, std::vector<KeyT*> keys, std::vector<ADataT*> data_a,
                  std::vector<BDataT*> data_b, const std::vector<SortOrder>& order) {
    assert(keys.size() > 0);
    assert(keys.size() == order.size());

    std::vector<KeyT> x;
    std::vector<KeyT> y;

    std::vector<BDataT> data_b1;
    std::vector<BDataT> data_b2;

    std::vector<ADataT> data_a1;
    std::vector<ADataT> data_a2;

    for (auto [sz, level] : net) {
        x.clear();
        y.clear();

        for (auto* k : keys) {
            auto [kx, ky] = level(*k);
            x.push_back(kx);
            y.push_back(ky);
        }
        assert(x[0].size() == sz);

        KeyT k_bits = compare_rows(x, y, order);

        // Cast down if BDataT != KeyT. TODO: better type handling here
        // For our standard table operations, BDataT == KeyT, but we want to support arbitrary
        // operations
        BDataT b_bits(k_bits.size());
        b_bits = k_bits;

        swap(x, y, k_bits);

        if (data_b.size() > 0) {
            data_b1.clear();
            data_b2.clear();

            for (auto* d : data_b) {
                auto [dx, dy] = level(*d);
                data_b1.push_back(dx);
                data_b2.push_back(dy);
            }
            swap(data_b1, data_b2, b_bits);
        }

        if (data_a.size() > 0) {
            ADataT a_bits = b_bits.b2a_bit();
            data_a1.clear();
            data_a2.clear();

            for (auto* d : data_a) {
                auto [dx, dy] = level(*d);
                data_a1.push_back(dx);
                data_a2.push_back(dy);
            }
            swap(data_a1, data_a2, a_bits);
        }
    }
}

/**
 * @brief Sort a single boolean vector with an arbitrary sorting network.
 */
template <typename Net, typename S, typename E>
void network_sort(const Net& net, BSharedVector<S, E>& vec, SortOrder order = SortOrder::ASC) {
    std::vector<BSharedVector<S, E>*> keys{&vec};
    network_sort(net, keys, std::vector<ASharedVector<S, E>*>{},
                 std::vector<BSharedVector<S, E>*>{}, {order});
}

/**
 * @brief Pairwise sorting network for tables.
 *
 * @tparam KeyT Key type
 * @tparam ADataT Arithmetic shared vector type
 * @tparam BDataT Boolean shared vector type
 * @param keys sorting keys
 * @param data_a arithmetic-shared data
 * @param data_b boolean-shared data
 * @param order whether ascending or descending. must be the same length as keys.
 */
template <typename KeyT, typename ADataT, typename BDataT = KeyT>
void pairwise_sort(std::vector<KeyT*> keys, std::vector<ADataT*> data_a,
                   std::vector<BDataT*> data_b, const std::vector<SortOrder>& order) {
    using EVec = std::remove_reference_t<decltype(keys[0]->vector)>;
    using Share = typename EVec::ShareT;
    PairwiseNetwork<Share, EVec> net(keys[0]->size());
    network_sort(net, keys, data_a, data_b, order);
}

/**
 * @brief Sort a single vector with the pairwise network.
 */
template <typename S, typename E>
void pairwise_sort(BSharedVector<S, E>& vec, SortOrder order = SortOrder::ASC) {
    PairwiseNetwork<S, E> net(vec.size());
    network_sort(net, vec, order);
}

/**
 * @brief Bitonic sorting network for tables. Input length must be a power of two.
 */
template <typename KeyT, typename ADataT, typename BDataT = KeyT>
void bitonic_sort(std::vector<KeyT*> keys, std::vector<ADataT*> data_a,
                  std::vector<BDataT*> data_b, const std::vector<SortOrder>& order) {
    using EVec = std::remove_reference_t<decltype(keys[0]->vector)>;
    using Share = typename EVec::ShareT;
    BitonicNetwork<Share, EVec> net(keys[0]->size());
    network_sort(net, keys, data_a, data_b, order);
}

/**
 * @brief Sort a single vector with the power-of-two bitonic network.
 */
template <typename S, typename E>
void bitonic_sort(BSharedVector<S, E>& vec, SortOrder order = SortOrder::ASC) {
    BitonicNetwork<S, E> net(vec.size());
    network_sort(net, vec, order);
}

}  // namespace orq::operators

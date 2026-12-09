#include <algorithm>
#include <functional>
#include <numeric>
#include <string>
#include <type_traits>
#include <vector>

#include "orq.h"

using namespace orq::debug;
using namespace orq::service;
using namespace COMPILED_MPC_PROTOCOL_NAMESPACE;

using B = BSharedVector<int>;
using A = ASharedVector<int>;

template <typename SortFn>
void test_vector(const std::string& name, const orq::Vector<int>& data, SortFn sort_one) {
    {
        B v = secret_share_b(data, 0);
        single_cout_nonl(name + " asc... ");
        sort_one(v, SortOrder::ASC);
        auto opened = v.open();
        std::vector<int> expect(data.begin(), data.end());
        std::sort(expect.begin(), expect.end());
        for (size_t i = 0; i < expect.size(); ++i) {
            assert(opened[i] == expect[i]);
        }
        single_cout("OK");
    }
    {
        B v = secret_share_b(data, 0);
        single_cout_nonl(name + " desc... ");
        sort_one(v, SortOrder::DESC);
        auto opened = v.open();
        std::vector<int> expect(data.begin(), data.end());
        std::sort(expect.begin(), expect.end(), std::greater<int>());
        for (size_t i = 0; i < expect.size(); ++i) {
            assert(opened[i] == expect[i]);
        }
        single_cout("OK");
    }
}

// k1 ascending, k2 descending, then original index. `b` is a boolean payload and `a` is an
// arithmetic payload. The index key makes ties unique, which is what table sort does too.
struct MixedRow {
    int k1, k2, b, a, id;
};

template <template <typename, typename> class Net>
void sort_mixed(std::vector<B*>& keys, std::vector<A*>& data_a, std::vector<B*>& data_b) {
    using E = std::decay_t<decltype(keys[0]->vector)>;
    Net<int, E> net(keys[0]->size());
    orq::operators::network_sort(net, keys, data_a, data_b,
                                 {SortOrder::ASC, SortOrder::DESC, SortOrder::ASC});
}

template <template <typename, typename> class Net>
void test_mixed(const std::string& name, const std::vector<MixedRow>& input) {
    orq::Vector<int> k1(input.size()), k2(input.size()), b(input.size()), a(input.size()),
        id(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        k1[i] = input[i].k1;
        k2[i] = input[i].k2;
        b[i] = input[i].b;
        a[i] = input[i].a;
        id[i] = static_cast<int>(i);
    }

    B sk1 = secret_share_b(k1, 0);
    B sk2 = secret_share_b(k2, 0);
    B sid = secret_share_b(id, 0);
    B sb = secret_share_b(b, 0);
    A sa = secret_share_a(a, 0);

    std::vector<B*> keys{&sk1, &sk2, &sid};
    std::vector<A*> data_a{&sa};
    std::vector<B*> data_b{&sb};
    sort_mixed<Net>(keys, data_a, data_b);

    auto rows = input;
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i].id = static_cast<int>(i);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const MixedRow& x, const MixedRow& y) {
        if (x.k1 != y.k1) {
            return x.k1 < y.k1;
        }
        if (x.k2 != y.k2) {
            return x.k2 > y.k2;
        }
        return x.id < y.id;
    });

    auto ok1 = sk1.open();
    auto ok2 = sk2.open();
    auto ob = sb.open();
    auto oa = sa.open();
    for (size_t i = 0; i < rows.size(); ++i) {
        assert(ok1[i] == rows[i].k1);
        assert(ok2[i] == rows[i].k2);
        assert(ob[i] == rows[i].b);
        assert(oa[i] == rows[i].a);
    }
    single_cout(name + " OK");
}

// Public row index, matching the id column table sort appends so ties keep input order.
template <typename E>
B row_id(size_t n) {
    orq::Vector<int> id_vec(n);
    std::iota(id_vec.begin(), id_vec.end(), 0);
    return runTime->public_share<E::replicationNumber>(id_vec);
}

template <template <typename, typename> class Net>
void sort_bool_table(EncodedTable<int>& t) {
    auto c1 = t.asBSharedVector("[col_1]");
    auto c2 = t.asBSharedVector("[col_2]");
    auto c3 = t.asBSharedVector("[col_3]");
    using E = std::decay_t<decltype(c1.vector)>;
    B id = row_id<E>(c1.size());
    std::vector<B*> keys{&c1, &c2, &c3, &id};
    Net<int, E> net(c1.size());
    orq::operators::network_sort(
        net, keys, std::vector<A*>{}, std::vector<B*>{},
        {SortOrder::DESC, SortOrder::ASC, SortOrder::DESC, SortOrder::ASC});
}

template <template <typename, typename> class Net>
void sort_mixed_table(EncodedTable<int>& t) {
    auto c1 = t.asBSharedVector("[col_1]");
    auto c3 = t.asBSharedVector("[col_3]");
    auto c2 = t.asASharedVector("col_2");
    using E = std::decay_t<decltype(c1.vector)>;
    B id = row_id<E>(c1.size());
    std::vector<B*> keys{&c1, &c3, &id};
    std::vector<A*> data_a{&c2};
    Net<int, E> net(c1.size());
    orq::operators::network_sort(net, keys, data_a, std::vector<B*>{},
                                 {SortOrder::DESC, SortOrder::ASC, SortOrder::ASC});
}

template <typename SortBool, typename SortMixed>
void test_tables(const std::string& name, const std::vector<orq::Vector<int>>& columns,
                 SortBool sort_bool, SortMixed sort_mixed) {
    {
        single_cout_nonl(name + " table, boolean columns... ");
        EncodedTable<int> t = secret_share(columns, {"[col_1]", "[col_2]", "[col_3]"});
        sort_bool(t);
        DataTable<int> truth = {{INT_MAX, 111, 111, 111, 5, 5, 5, 0},
                                {INT_MIN, -14, -14, -4, 13, 13, 20, 0},
                                {INT_MIN, -11233, INT_MIN, 0, 7, 7, 7, 6423}};
        DataTable<int> opened = t.open();
        for (int i = 0; i < truth.size(); i++) {
            assert(opened[i].same_as(truth[i]));
        }
        single_cout("OK");
    }
    {
        single_cout_nonl(name + " table, arithmetic column... ");
        EncodedTable<int> t = secret_share(columns, {"[col_1]", "col_2", "[col_3]"});
        sort_mixed(t);
        DataTable<int> truth = {
            {INT_MAX, 111, 111, 111, 5, 5, 5, 0},
            {INT_MIN, INT_MIN, -11233, 0, 7, 7, 7, 6423},
            {INT_MIN, -14, -14, -4, 13, 20, 13, 0},
        };
        DataTable<int> opened = t.open();
        for (int i = 0; i < truth.size(); i++) {
            assert(opened[i].same_as(truth[i]));
        }
        single_cout("OK");
    }
}

int main(int argc, char** argv) {
    orq_init(argc, argv);

    // **************************************** //
    //             Test swapping                //
    // **************************************** //

    // Input plaintext data for testing secure comparison
    orq::Vector<int> data_a = {111, -14, 0, -156, INT_MAX, 18};
    orq::Vector<int> data_b = {98, -4, 0, 2847, INT_MIN, -4491};
    // Input bits to test secure swapping (1 means that the respective elements in data_a and data_b
    // will be swapped)
    orq::Vector<int> bits = {0, 1, 1, 1, 1, 0};

    // Secret-share original vectors using boolean sharing
    BSharedVector<int> v1 = secret_share_b(data_a, 0);
    BSharedVector<int> v2 = secret_share_b(data_b, 0);
    // Secret-share original bits using boolean sharing
    BSharedVector<int> vb = secret_share_b(bits, 0);

    single_cout_nonl("Swapping... ");

    // Apply elementwise Secure swap according to the given bits
    orq::operators::swap(v1, v2, vb);
    // Compare swapped vectors with ground truth
    auto v1_open = v1.open();
    auto v2_open = v2.open();
    assert(v1_open.same_as({111, -4, 0, 2847, INT_MIN, 18}) &&
           v2_open.same_as({98, -14, 0, -156, INT_MAX, -4491}));

    single_cout("OK");

    // **************************************** //
    //                Test sort                 //
    // **************************************** //

    orq::Vector<int> unordered = {0, 5, 4, 7, -1, -2, 8, 1};
    orq::Vector<int> near_max = {0, INT_MAX / 2, -1, 42, 87, 100, -444, -13};
    orq::Vector<int> over_max = {0, INT_MAX / 2 + 1, -1, 42, 87, 100, -444, -13};

    auto test_pow2 = [&](const std::string& name, auto sort_one) {
        test_vector(name, unordered, sort_one);
        test_vector(name + " INT_MAX/2", near_max, sort_one);
        test_vector(name + " INT_MAX/2+1", over_max, sort_one);
    };

    test_pow2("Bitonic", [](B& v, SortOrder order) { orq::operators::bitonic_sort(v, order); });
    test_pow2("Pairwise", [](B& v, SortOrder order) { orq::operators::pairwise_sort(v, order); });
    test_pow2("Forward", [](B& v, SortOrder order) {
        using E = std::decay_t<decltype(v.vector)>;
        orq::operators::ForwardBitonicNetwork<int, E> net(v.size());
        orq::operators::network_sort(net, v, order);
    });

    // Pairwise and the forward bitonic network are defined for every length.
    for (int n : {1, 2, 3, 5, 6, 7, 9}) {
        orq::Vector<int> data(n);
        for (int i = 0; i < n; ++i) {
            data[i] = ((i * 5) % (n + 3)) - 2;
        }
        if (n > 1) {
            data[0] = data[n / 2];
        }
        auto label = "n=" + std::to_string(n) + " ";
        test_vector(label + "pairwise", data,
                    [](B& v, SortOrder order) { orq::operators::pairwise_sort(v, order); });
        test_vector(label + "forward", data, [](B& v, SortOrder order) {
            using E = std::decay_t<decltype(v.vector)>;
            orq::operators::ForwardBitonicNetwork<int, E> net(v.size());
            orq::operators::network_sort(net, v, order);
        });
    }

    std::vector<MixedRow> mixed_pow2 = {{3, 1, 30, 300, 0}, {1, 4, 10, 100, 0}, {3, 1, 31, 301, 0},
                                        {2, 0, 20, 200, 0}, {1, 9, 11, 110, 0}, {2, 8, 28, 280, 0},
                                        {0, 1, 1, 10, 0},   {3, 0, 32, 320, 0}};
    std::vector<MixedRow> mixed_any = {{3, 1, 30, 300, 0},
                                       {1, 4, 10, 100, 0},
                                       {3, 1, 31, 301, 0},
                                       {2, 0, 20, 200, 0},
                                       {0, 1, 1, 10, 0}};

    test_mixed<orq::operators::BitonicNetwork>("Mixed columns, bitonic...", mixed_pow2);
    test_mixed<orq::operators::PairwiseNetwork>("Mixed columns, pairwise...", mixed_pow2);
    test_mixed<orq::operators::PairwiseNetwork>("Mixed columns, pairwise n=5...", mixed_any);
    test_mixed<orq::operators::ForwardBitonicNetwork>("Mixed columns, forward...", mixed_pow2);
    test_mixed<orq::operators::ForwardBitonicNetwork>("Mixed columns, forward n=5...", mixed_any);

    // **************************************** //
    //             Test table sort              //
    // **************************************** //

    // // // WARNING // // //
    // These tests are pretty unreliable, because they rely on the order of
    // columns being returned by the table library. This is dependent on the
    // iterator order of the map, which should be consistent but may be
    // arbitrary. This is only a temporary solution until we implement a
    // plaintext table type.

    std::vector<orq::Vector<int>> columns = {{111, 111, 0, 111, INT_MAX, 5, 5, 5},
                                             {-14, -4, 0, -14, INT_MIN, 13, 20, 13},
                                             {INT_MIN, 0, 6423, -11233, INT_MIN, 7, 7, 7}};

    // Sort on a single column. This stays on the table API, which selects pairwise.
    single_cout_nonl("Table sort on one column...");
    {
        auto expected = (columns[0] * columns[1] * columns[2]);
        expected.prefix_sum();

        EncodedTable<int> t = secret_share(columns, {"[A]", "[B]", "[C]"});
        t.sort({"[A]"}, ASC, orq::SortingProtocol::NETWORK);
        auto open = t.open_with_schema();

        auto col_a = t.get_column(open, "[A]");
        auto col_b = t.get_column(open, "[B]");
        auto col_c = t.get_column(open, "[C]");

        assert(std::is_sorted(std::begin(col_a), std::end(col_a)));

        auto got_dot_prod = (col_a * col_b * col_c);
        got_dot_prod.prefix_sum();

        assert(got_dot_prod.back() == expected.back());
    }
    single_cout("OK");

    single_cout_nonl("Table sort DESC on one column...");
    {
        auto expected = (columns[0] * columns[1] * columns[2]);
        expected.prefix_sum();

        EncodedTable<int> t = secret_share(columns, {"[A]", "[B]", "[C]"});
        t.sort({"[A]"}, DESC, orq::SortingProtocol::NETWORK);
        auto open = t.open_with_schema();

        auto col_a = t.get_column(open, "[A]");
        auto col_b = t.get_column(open, "[B]");
        auto col_c = t.get_column(open, "[C]");

        auto got_dot_prod = (col_a * col_b * col_c);
        got_dot_prod.prefix_sum();

        assert(got_dot_prod.back() == expected.back());

        col_a.reverse();

        assert(std::is_sorted(std::begin(col_a), std::end(col_a)));
    }
    single_cout("OK");

    // The table API path (pairwise, plus a public id key for stability).
    test_tables(
        "Table API", columns,
        [](EncodedTable<int>& t) {
            t.sort({{"[col_1]", DESC}, {"[col_2]", ASC}, {"[col_3]", DESC}},
                   orq::SortingProtocol::NETWORK);
        },
        [](EncodedTable<int>& t) {
            t.sort({{"[col_1]", DESC}, {"[col_3]", ASC}}, orq::SortingProtocol::NETWORK);
        });

    test_tables("Bitonic", columns, sort_bool_table<orq::operators::BitonicNetwork>,
                sort_mixed_table<orq::operators::BitonicNetwork>);
    test_tables("Pairwise", columns, sort_bool_table<orq::operators::PairwiseNetwork>,
                sort_mixed_table<orq::operators::PairwiseNetwork>);
    test_tables("Forward", columns, sort_bool_table<orq::operators::ForwardBitonicNetwork>,
                sort_mixed_table<orq::operators::ForwardBitonicNetwork>);

    return 0;
}

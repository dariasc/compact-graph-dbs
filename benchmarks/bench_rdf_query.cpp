#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc < 6 || argc > 7) {
        std::cout << "Usage: " << argv[0] << " <dataset> <queries> <limit> <index-kind> <query-type> [veo]"
                  << std::endl;
        return 0;
    }

    std::string dataset = argv[1];
    std::string queries = argv[2];
    uint64_t limit = std::atoll(argv[3]);
    std::string index_kind = argv[4];
    std::string type = argv[5];
    std::string veo = argc > 6 ? argv[6] : "adaptive";

    return bench::dispatch_rdf_query(dataset, queries, limit, index_kind, type, veo);
}

#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc != 6) {
        std::cout << argv[0] << " <index> <queries> <updates> <limit> <index-kind>" << std::endl;
        return 0;
    }

    std::string index = argv[1];
    std::string queries = argv[2];
    std::string updates = argv[3];
    uint64_t limit = std::atoll(argv[4]);
    std::string index_kind = argv[5];

    std::cout << "===================" << std::endl;
    std::cout << "Index: " << index << std::endl;
    std::cout << "Queries: " << queries << std::endl;
    std::cout << "Updates: " << updates << std::endl;
    std::cout << "Limit: " << limit << std::endl;
    std::cout << "Index kind: " << index_kind << std::endl;
    std::cout << "===================" << std::endl << std::endl;

    return bench::dispatch_indels(index, queries, updates, limit, index_kind);
}

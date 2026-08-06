#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc < 8 || argc > 9) {
        std::cout << argv[0]
                  << " <index> <queries> <updates> <ratio> <limit> <index-kind> <query-type> [veo]" << std::endl;
        return 0;
    }

    std::string index = argv[1];
    std::string queries = argv[2];
    std::string updates = argv[3];
    float ratio = std::atof(argv[4]);
    uint64_t limit = std::atoll(argv[5]);
    std::string index_kind = argv[6];
    std::string type = argv[7];
    std::string veo = argc > 8 ? argv[8] : "adaptive";

    std::cout << "===================" << std::endl;
    std::cout << "Index: " << index << std::endl;
    std::cout << "Queries: " << queries << std::endl;
    std::cout << "Updates: " << updates << std::endl;
    std::cout << "Ratio: " << ratio << std::endl;
    std::cout << "Limit: " << limit << std::endl;
    std::cout << "Index kind: " << index_kind << std::endl;
    std::cout << "Type: " << type << std::endl;
    std::cout << "VEO: " << veo << std::endl;
    std::cout << "===================" << std::endl << std::endl;

    return bench::dispatch_update(index, queries, updates, ratio, limit, index_kind, type, veo);
}

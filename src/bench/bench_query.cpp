#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc < 6 || argc > 8) {
        std::cout << "Usage: " << argv[0] << " <index> <queries> <limit> <index-kind> <query-type> [timeout] [veo]"
                  << std::endl;
        return 0;
    }

    std::string index = argv[1];
    std::string queries = argv[2];
    uint64_t limit = std::atoll(argv[3]);
    std::string index_kind = argv[4];
    std::string type = argv[5];
    uint64_t timeout = 600;
    std::string veo = "adaptive";

    if (argc > 6) {
        std::string optional = argv[6];
        if (optional == "adaptive" || optional == "simple" || optional == "adaptive-intersection" ||
            optional == "simple-intersection") {
            veo = optional;
        } else {
            timeout = std::atoll(argv[6]);
        }
    }
    if (argc > 7) {
        veo = argv[7];
    }

    return bench::dispatch_id_query(index, queries, limit, index_kind, type, timeout, veo);
}

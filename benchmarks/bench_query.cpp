#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc < 6 || argc > 9) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <limit> <index-kind> <query-type> [timeout] [adaptive|simple] [scalar|intersection]"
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
    std::string predictor = "scalar";

    for (int i = 6; i < argc; ++i) {
        std::string optional = argv[i];
        if (optional == "adaptive" || optional == "simple") {
            veo = optional;
        } else if (optional == "scalar" || optional == "intersection") {
            predictor = optional;
        } else {
            timeout = std::atoll(argv[i]);
        }
    }

    return bench::dispatch_id_query(index, queries, limit, index_kind, type, timeout, veo, predictor);
}

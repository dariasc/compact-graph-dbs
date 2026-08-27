#include "bench_common.hpp"

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cout << argv[0] << " <dataset> <index-kind>" << std::endl;
        return 0;
    }

    try {
        return bench::dispatch_rdf_build(argv[1], argv[2]);
    } catch (const char* msg) {
        std::cerr << msg << std::endl;
    }
    return 1;
}

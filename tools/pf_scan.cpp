// Command-line check of the scanner on a real map file.
//
//   pf_scan FILE.osm.pbf [NAME]
//
// Prints how many places the file holds and, with NAME, the best matches.
// Exits with 1 if the file cannot be read or holds no places. Needs zlib:
//
//   g++ -std=c++17 -O2 core/pbf_places.cpp tools/pf_scan.cpp -lz -o pf_scan
#include "../core/pbf_places.h"

#include <zlib.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

bool zlib_inflate(const uint8_t* in, size_t in_len, size_t raw_size, std::vector<uint8_t>& out)
{
    out.resize(raw_size);
    uLongf len = static_cast<uLongf>(raw_size);
    const int rc = uncompress(out.data(), &len, in, static_cast<uLong>(in_len));
    return rc == Z_OK && len == raw_size;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: pf_scan FILE.osm.pbf [NAME]\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }

    std::vector<pf::Place> places;
    const pf::ScanResult r = pf::scan_places(in, zlib_inflate, places);
    if (!r.ok) {
        std::fprintf(stderr, "scan failed: %s\n", r.error.c_str());
        return 1;
    }
    std::printf("%llu bytes, %llu blocks, %llu nodes, %llu named places\n",
                static_cast<unsigned long long>(r.stats.bytes),
                static_cast<unsigned long long>(r.stats.blobs),
                static_cast<unsigned long long>(r.stats.nodes),
                static_cast<unsigned long long>(r.stats.places));

    if (argc >= 3) {
        const std::vector<const pf::Place*> hits = pf::search(places, argv[2], 10);
        std::printf("%zu match(es) for \"%s\"\n", hits.size(), argv[2]);
        for (const pf::Place* p : hits) {
            std::printf("  %-32s %-14s %.5f, %.5f\n", p->name.c_str(), p->kind.c_str(), p->lat, p->lon);
        }
    } else {
        for (size_t i = 0; i < places.size() && i < 10; ++i) {
            std::printf("  %-32s %-14s %.5f, %.5f\n", places[i].name.c_str(), places[i].kind.c_str(),
                        places[i].lat, places[i].lon);
        }
    }
    return places.empty() ? 1 : 0;
}

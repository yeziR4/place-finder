// Reads an OpenStreetMap .osm.pbf file and pulls out the named places in it
// (cities, towns, villages and so on), then searches them by name.
//
// Plain C++17 with no Qt and no third-party library, so it can be tested on
// its own. Map files are zlib-compressed in blocks; the caller passes the
// function that inflates one block, which keeps zlib out of this code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <vector>

namespace pf {

struct Place {
    int64_t id = 0;
    std::string name;
    std::string name_en; // empty when the map has no English name
    std::string kind;    // the value of the `place` tag: city, town, village...
    double lat = 0.0;
    double lon = 0.0;
};

struct ScanStats {
    uint64_t bytes = 0;  // bytes of the file read so far
    uint64_t blobs = 0;  // file blocks read
    uint64_t nodes = 0;  // map points seen
    uint64_t places = 0; // named places kept
};

struct ScanResult {
    bool ok = false;
    bool cancelled = false;
    std::string error; // set when ok is false and the scan was not cancelled
    ScanStats stats;
};

/// Inflate `in_len` bytes at `in` into `out`. `raw_size` is the size the file
/// says the result has. Return false if the data does not inflate to that size.
using Inflate = std::function<bool(const uint8_t* in, size_t in_len, size_t raw_size,
                                   std::vector<uint8_t>& out)>;

/// Called after each file block. Return false to stop the scan.
using Progress = std::function<bool(const ScanStats&)>;

/// Read a whole .osm.pbf stream and append every named place to `out`.
ScanResult scan_places(std::istream& in, const Inflate& inflate, std::vector<Place>& out,
                       const Progress& progress = nullptr);

/// Order of importance of a place kind; lower comes first.
int kind_rank(const std::string& kind);

/// Places whose name (or English name) matches `query`, best first.
/// Matching ignores the case of ASCII letters. At most `limit` results.
std::vector<const Place*> search(const std::vector<Place>& places, const std::string& query,
                                 size_t limit);

} // namespace pf

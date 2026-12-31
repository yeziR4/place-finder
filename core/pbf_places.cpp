#include "pbf_places.h"

#include <algorithm>
#include <cstring>

// File layout (https://wiki.openstreetmap.org/wiki/PBF_Format):
//
//   file   := { u32 big-endian header length, BlobHeader, Blob }*
//   Blob   := raw bytes or zlib bytes of an OSMHeader or OSMData block
//   OSMData = PrimitiveBlock { string table, groups of nodes/ways/relations }
//
// Only nodes are read: a named place is a node with a `place` tag and a
// `name` tag. Ways and relations are skipped without being decoded.

namespace pf {
namespace {

// The format's own limits. Anything larger is a broken or hostile file.
const uint32_t kMaxHeaderBytes = 64 * 1024;
const uint64_t kMaxBlobBytes = 32ull * 1024 * 1024;

// A cursor over protobuf bytes. Every read checks the bounds; once `bad` is
// set, later reads return zeros and the caller reports the block as corrupt.
struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    bool bad = false;

    Reader() = default;
    Reader(const uint8_t* begin, size_t len) : p(begin), end(begin + len) {}

    bool more() const { return !bad && p < end; }
    size_t left() const { return static_cast<size_t>(end - p); }

    uint64_t varint()
    {
        uint64_t value = 0;
        for (int shift = 0; shift < 70; shift += 7) {
            if (p >= end) break;
            const uint8_t byte = *p++;
            if (shift < 64) value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            if ((byte & 0x80) == 0) return value;
        }
        bad = true;
        return 0;
    }

    int64_t svarint()
    {
        const uint64_t v = varint();
        return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1);
    }

    Reader bytes()
    {
        const uint64_t len = varint();
        if (bad || len > left()) {
            bad = true;
            return Reader();
        }
        Reader sub(p, static_cast<size_t>(len));
        p += len;
        return sub;
    }

    void skip(uint32_t wire)
    {
        switch (wire) {
        case 0: varint(); break;
        case 1: if (left() < 8) bad = true; else p += 8; break;
        case 2: bytes(); break;
        case 5: if (left() < 4) bad = true; else p += 4; break;
        default: bad = true; break;
        }
    }
};

struct Field {
    uint32_t number = 0;
    uint32_t wire = 0;
};

Field next_field(Reader& r)
{
    const uint64_t tag = r.varint();
    return Field{static_cast<uint32_t>(tag >> 3), static_cast<uint32_t>(tag & 7)};
}

struct Text {
    const uint8_t* p = nullptr;
    size_t len = 0;

    bool is(const char* s) const { return len == std::strlen(s) && std::memcmp(p, s, len) == 0; }
    std::string str() const { return std::string(reinterpret_cast<const char*>(p), len); }
};

// One decoded block: its strings, the keys this code cares about, and the
// numbers that turn stored coordinates into degrees.
struct Block {
    std::vector<Text> strings;
    int64_t place_key = -1;
    int64_t name_key = -1;
    int64_t name_en_key = -1;
    int64_t granularity = 100;
    int64_t lat_offset = 0;
    int64_t lon_offset = 0;

    double degrees(int64_t offset, int64_t stored) const
    {
        return 1e-9 * static_cast<double>(offset + granularity * stored);
    }

    const Text* text(uint64_t index) const
    {
        return index < strings.size() ? &strings[index] : nullptr;
    }
};

struct Tags {
    const Text* kind = nullptr;
    const Text* name = nullptr;
    const Text* name_en = nullptr;

    void see(const Block& block, uint64_t key, uint64_t value)
    {
        const int64_t k = static_cast<int64_t>(key);
        if (k == block.place_key) kind = block.text(value);
        else if (k == block.name_key) name = block.text(value);
        else if (k == block.name_en_key) name_en = block.text(value);
    }
};

void keep(const Block& block, const Tags& tags, int64_t id, int64_t lat, int64_t lon,
          std::vector<Place>& out, ScanStats& stats)
{
    if (!tags.kind || !tags.name || tags.name->len == 0) return;
    Place place;
    place.id = id;
    place.name = tags.name->str();
    if (tags.name_en) place.name_en = tags.name_en->str();
    place.kind = tags.kind->str();
    place.lat = block.degrees(block.lat_offset, lat);
    place.lon = block.degrees(block.lon_offset, lon);
    out.push_back(std::move(place));
    ++stats.places;
}

// Nodes stored one message each (rare in real files, but allowed).
bool read_node(Reader r, const Block& block, std::vector<Place>& out, ScanStats& stats)
{
    int64_t id = 0, lat = 0, lon = 0;
    std::vector<uint64_t> keys, vals;
    while (r.more()) {
        const Field f = next_field(r);
        if (f.number == 1 && f.wire == 0) id = r.svarint();
        else if (f.number == 8 && f.wire == 0) lat = r.svarint();
        else if (f.number == 9 && f.wire == 0) lon = r.svarint();
        else if ((f.number == 2 || f.number == 3) && f.wire == 2) {
            Reader packed = r.bytes();
            std::vector<uint64_t>& into = f.number == 2 ? keys : vals;
            while (packed.more()) into.push_back(packed.varint());
            if (packed.bad) return false;
        } else if ((f.number == 2 || f.number == 3) && f.wire == 0) {
            (f.number == 2 ? keys : vals).push_back(r.varint());
        } else r.skip(f.wire);
    }
    if (r.bad || keys.size() != vals.size()) return false;

    ++stats.nodes;
    Tags tags;
    for (size_t i = 0; i < keys.size(); ++i) tags.see(block, keys[i], vals[i]);
    keep(block, tags, id, lat, lon, out, stats);
    return true;
}

// Nodes stored as parallel arrays. Ids and coordinates are differences from
// the previous node; tags are key,value pairs with a 0 after each node's
// tags. An empty tag array means no node in the group has tags.
bool read_dense(Reader r, const Block& block, std::vector<Place>& out, ScanStats& stats)
{
    Reader ids, lats, lons, tags;
    while (r.more()) {
        const Field f = next_field(r);
        if (f.wire == 2 && f.number == 1) ids = r.bytes();
        else if (f.wire == 2 && f.number == 8) lats = r.bytes();
        else if (f.wire == 2 && f.number == 9) lons = r.bytes();
        else if (f.wire == 2 && f.number == 10) tags = r.bytes();
        else r.skip(f.wire);
    }
    if (r.bad) return false;

    const bool has_tags = tags.more();
    const bool want_tags = has_tags && block.place_key >= 0 && block.name_key >= 0;
    int64_t id = 0, lat = 0, lon = 0;
    while (ids.more()) {
        id += ids.svarint();
        lat += lats.svarint();
        lon += lons.svarint();
        if (ids.bad || lats.bad || lons.bad) return false;
        ++stats.nodes;

        if (!has_tags) continue;
        Tags found;
        for (;;) {
            const uint64_t key = tags.varint();
            if (tags.bad) return false;
            if (key == 0) break;
            const uint64_t value = tags.varint();
            if (tags.bad) return false;
            if (want_tags) found.see(block, key, value);
        }
        if (want_tags) keep(block, found, id, lat, lon, out, stats);
    }
    // Every array must describe the same number of nodes.
    return !ids.bad && !lats.more() && !lons.more();
}

bool read_group(Reader r, const Block& block, std::vector<Place>& out, ScanStats& stats)
{
    while (r.more()) {
        const Field f = next_field(r);
        if (f.wire == 2 && f.number == 1) {
            if (!read_node(r.bytes(), block, out, stats)) return false;
        } else if (f.wire == 2 && f.number == 2) {
            if (!read_dense(r.bytes(), block, out, stats)) return false;
        } else {
            r.skip(f.wire); // ways, relations, changesets
        }
    }
    return !r.bad;
}

bool read_block(const uint8_t* data, size_t len, std::vector<Place>& out, ScanStats& stats)
{
    Block block;
    std::vector<Reader> groups;

    Reader r(data, len);
    while (r.more()) {
        const Field f = next_field(r);
        if (f.wire == 2 && f.number == 1) {
            Reader table = r.bytes();
            while (table.more()) {
                const Field s = next_field(table);
                if (s.wire == 2 && s.number == 1) {
                    Reader text = table.bytes();
                    block.strings.push_back(Text{text.p, text.bad ? 0 : text.left()});
                } else table.skip(s.wire);
            }
            if (table.bad) return false;
        } else if (f.wire == 2 && f.number == 2) {
            groups.push_back(r.bytes());
        } else if (f.wire == 0 && f.number == 17) {
            block.granularity = static_cast<int64_t>(r.varint());
        } else if (f.wire == 0 && f.number == 19) {
            block.lat_offset = static_cast<int64_t>(r.varint());
        } else if (f.wire == 0 && f.number == 20) {
            block.lon_offset = static_cast<int64_t>(r.varint());
        } else r.skip(f.wire);
    }
    if (r.bad) return false;

    // Index 0 of the string table is reserved (it marks the end of a node's
    // tags), so a real key never has index 0.
    for (size_t i = 1; i < block.strings.size(); ++i) {
        const Text& s = block.strings[i];
        if (block.place_key < 0 && s.is("place")) block.place_key = static_cast<int64_t>(i);
        else if (block.name_key < 0 && s.is("name")) block.name_key = static_cast<int64_t>(i);
        else if (block.name_en_key < 0 && s.is("name:en")) block.name_en_key = static_cast<int64_t>(i);
    }

    for (const Reader& group : groups) {
        if (!read_group(group, block, out, stats)) return false;
    }
    return true;
}

bool read_exact(std::istream& in, uint8_t* into, size_t len)
{
    in.read(reinterpret_cast<char*>(into), static_cast<std::streamsize>(len));
    return static_cast<size_t>(in.gcount()) == len;
}

ScanResult failed(ScanResult result, const std::string& error)
{
    result.ok = false;
    result.error = error + " (block " + std::to_string(result.stats.blobs + 1) + ")";
    return result;
}

char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lowered(const std::string& s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), lower);
    return out;
}

// 0 exact, 1 starts with, 2 a word in it starts with, 3 contains, -1 no match.
int match_score(const std::string& name, const std::string& query)
{
    if (name.empty()) return -1;
    const std::string hay = lowered(name);
    if (hay == query) return 0;
    const size_t at = hay.find(query);
    if (at == std::string::npos) return -1;
    if (at == 0) return 1;
    for (size_t pos = at; pos != std::string::npos; pos = hay.find(query, pos + 1)) {
        const char before = hay[pos - 1];
        if (before == ' ' || before == '-' || before == '(' || before == '/') return 2;
    }
    return 3;
}

} // namespace

ScanResult scan_places(std::istream& in, const Inflate& inflate, std::vector<Place>& out,
                       const Progress& progress)
{
    ScanResult result;
    std::vector<uint8_t> header, blob, inflated;

    for (;;) {
        uint8_t prefix[4];
        in.read(reinterpret_cast<char*>(prefix), 4);
        const std::streamsize got = in.gcount();
        if (got == 0) break; // clean end of file
        if (got != 4) return failed(result, "the file ends in the middle of a block length");

        const uint32_t header_len = (static_cast<uint32_t>(prefix[0]) << 24)
                                  | (static_cast<uint32_t>(prefix[1]) << 16)
                                  | (static_cast<uint32_t>(prefix[2]) << 8)
                                  | static_cast<uint32_t>(prefix[3]);
        if (header_len == 0 || header_len > kMaxHeaderBytes) {
            return failed(result, "not a map file: block header of " + std::to_string(header_len) + " bytes");
        }
        header.resize(header_len);
        if (!read_exact(in, header.data(), header_len)) {
            return failed(result, "the file ends in the middle of a block header");
        }

        Text type;
        uint64_t data_size = 0;
        bool has_size = false;
        Reader h(header.data(), header.size());
        while (h.more()) {
            const Field f = next_field(h);
            if (f.wire == 2 && f.number == 1) {
                Reader t = h.bytes();
                type = Text{t.p, t.bad ? 0 : t.left()};
            } else if (f.wire == 0 && f.number == 3) {
                data_size = h.varint();
                has_size = true;
            } else h.skip(f.wire);
        }
        if (h.bad || !has_size) return failed(result, "a block header is corrupt");
        if (data_size > kMaxBlobBytes) {
            return failed(result, "a block claims " + std::to_string(data_size) + " bytes, over the format's limit");
        }

        blob.resize(static_cast<size_t>(data_size));
        if (!read_exact(in, blob.data(), blob.size())) {
            return failed(result, "the file ends in the middle of a block");
        }

        if (type.is("OSMData")) {
            Reader raw, zipped;
            bool has_raw = false, has_zipped = false, other_compression = false;
            uint64_t raw_size = 0;
            Reader b(blob.data(), blob.size());
            while (b.more()) {
                const Field f = next_field(b);
                if (f.wire == 2 && f.number == 1) { raw = b.bytes(); has_raw = true; }
                else if (f.wire == 0 && f.number == 2) raw_size = b.varint();
                else if (f.wire == 2 && f.number == 3) { zipped = b.bytes(); has_zipped = true; }
                else if (f.wire == 2 && f.number >= 4 && f.number <= 7) { b.bytes(); other_compression = true; }
                else b.skip(f.wire);
            }
            if (b.bad) return failed(result, "a block is corrupt");

            const uint8_t* data = nullptr;
            size_t len = 0;
            if (has_raw) {
                data = raw.p;
                len = raw.left();
            } else if (has_zipped) {
                if (raw_size == 0 || raw_size > kMaxBlobBytes) {
                    return failed(result, "a compressed block has no valid size");
                }
                if (!inflate || !inflate(zipped.p, zipped.left(), static_cast<size_t>(raw_size), inflated)
                    || inflated.size() != raw_size) {
                    return failed(result, "a compressed block does not inflate");
                }
                data = inflated.data();
                len = inflated.size();
            } else if (other_compression) {
                return failed(result, "a block uses a compression this app does not read (only zlib)");
            } else {
                return failed(result, "a block has no data");
            }

            if (!read_block(data, len, out, result.stats)) {
                return failed(result, "the map data in a block is corrupt");
            }
        }

        ++result.stats.blobs;
        result.stats.bytes += 4ull + header_len + data_size;
        if (progress && !progress(result.stats)) {
            result.cancelled = true;
            return result;
        }
    }

    result.ok = true;
    return result;
}

int kind_rank(const std::string& kind)
{
    static const char* const order[] = {
        "country", "state", "region", "province", "city", "town", "suburb", "borough",
        "village", "quarter", "neighbourhood", "hamlet", "island", "islet", "locality",
    };
    int rank = 0;
    for (const char* k : order) {
        if (kind == k) return rank;
        ++rank;
    }
    return rank;
}

std::vector<const Place*> search(const std::vector<Place>& places, const std::string& query,
                                 size_t limit)
{
    struct Hit {
        int score;
        int rank;
        const Place* place;
    };

    // Trim, then fold ASCII case.
    size_t first = 0, last = query.size();
    while (first < last && query[first] == ' ') ++first;
    while (last > first && query[last - 1] == ' ') --last;
    const std::string q = lowered(query.substr(first, last - first));

    std::vector<const Place*> out;
    if (q.empty() || limit == 0) return out;

    std::vector<Hit> hits;
    for (const Place& place : places) {
        const int a = match_score(place.name, q);
        const int b = match_score(place.name_en, q);
        const int score = a < 0 ? b : (b < 0 ? a : std::min(a, b));
        if (score < 0) continue;
        hits.push_back(Hit{score, kind_rank(place.kind), &place});
    }

    std::sort(hits.begin(), hits.end(), [](const Hit& x, const Hit& y) {
        if (x.score != y.score) return x.score < y.score;
        if (x.rank != y.rank) return x.rank < y.rank;
        if (x.place->name.size() != y.place->name.size()) return x.place->name.size() < y.place->name.size();
        if (x.place->name != y.place->name) return x.place->name < y.place->name;
        return x.place->id < y.place->id;
    });

    if (hits.size() > limit) hits.resize(limit);
    out.reserve(hits.size());
    for (const Hit& hit : hits) out.push_back(hit.place);
    return out;
}

} // namespace pf

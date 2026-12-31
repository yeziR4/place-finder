// Tests for the map-file scanner. Each test builds a small .osm.pbf in memory
// with the writer below, so the tests need no map file and no zlib.
#include "../pbf_places.h"

#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("  FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failed;                                                          \
        }                                                                        \
    } while (0)

bool near(double a, double b) { return std::fabs(a - b) < 1e-7; }

// ---- a minimal protobuf / PBF writer ------------------------------------

using Bytes = std::string;

void put_varint(Bytes& out, uint64_t v)
{
    while (v >= 0x80) {
        out.push_back(static_cast<char>((v & 0x7f) | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<char>(v));
}

uint64_t zigzag(int64_t v) { return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63); }

void put_field_varint(Bytes& out, uint32_t number, uint64_t v)
{
    put_varint(out, (static_cast<uint64_t>(number) << 3) | 0);
    put_varint(out, v);
}

void put_field_bytes(Bytes& out, uint32_t number, const Bytes& v)
{
    put_varint(out, (static_cast<uint64_t>(number) << 3) | 2);
    put_varint(out, v.size());
    out += v;
}

struct TestNode {
    int64_t id;
    double lat;
    double lon;
    std::vector<std::pair<std::string, std::string>> tags;
};

struct BlockOptions {
    int64_t granularity = 100;
    int64_t lat_offset = 0;
    int64_t lon_offset = 0;
    bool dense = true;
};

// Builds one PrimitiveBlock holding the nodes.
Bytes primitive_block(const std::vector<TestNode>& nodes, const BlockOptions& opt = BlockOptions())
{
    std::vector<std::string> strings{""};
    auto index_of = [&strings](const std::string& s) {
        for (size_t i = 1; i < strings.size(); ++i)
            if (strings[i] == s) return static_cast<uint64_t>(i);
        strings.push_back(s);
        return static_cast<uint64_t>(strings.size() - 1);
    };
    auto stored = [&opt](double degrees, int64_t offset) {
        return static_cast<int64_t>(std::llround((degrees * 1e9 - static_cast<double>(offset))
                                                 / static_cast<double>(opt.granularity)));
    };

    Bytes group;
    if (opt.dense) {
        Bytes ids, lats, lons, tags;
        bool any_tags = false;
        for (const TestNode& n : nodes) any_tags = any_tags || !n.tags.empty();
        int64_t prev_id = 0, prev_lat = 0, prev_lon = 0;
        for (const TestNode& n : nodes) {
            const int64_t lat = stored(n.lat, opt.lat_offset);
            const int64_t lon = stored(n.lon, opt.lon_offset);
            put_varint(ids, zigzag(n.id - prev_id));
            put_varint(lats, zigzag(lat - prev_lat));
            put_varint(lons, zigzag(lon - prev_lon));
            prev_id = n.id;
            prev_lat = lat;
            prev_lon = lon;
            if (any_tags) {
                for (const auto& tag : n.tags) {
                    put_varint(tags, index_of(tag.first));
                    put_varint(tags, index_of(tag.second));
                }
                put_varint(tags, 0);
            }
        }
        Bytes dense;
        put_field_bytes(dense, 1, ids);
        put_field_bytes(dense, 8, lats);
        put_field_bytes(dense, 9, lons);
        if (any_tags) put_field_bytes(dense, 10, tags);
        put_field_bytes(group, 2, dense);
    } else {
        for (const TestNode& n : nodes) {
            Bytes keys, vals, node;
            for (const auto& tag : n.tags) {
                put_varint(keys, index_of(tag.first));
                put_varint(vals, index_of(tag.second));
            }
            put_field_varint(node, 1, zigzag(n.id));
            if (!n.tags.empty()) {
                put_field_bytes(node, 2, keys);
                put_field_bytes(node, 3, vals);
            }
            put_field_varint(node, 8, zigzag(stored(n.lat, opt.lat_offset)));
            put_field_varint(node, 9, zigzag(stored(n.lon, opt.lon_offset)));
            put_field_bytes(group, 1, node);
        }
    }
    // A way, to check that other kinds of data are skipped.
    Bytes way;
    put_field_varint(way, 1, 77);
    put_field_bytes(group, 3, way);

    Bytes table;
    for (const std::string& s : strings) put_field_bytes(table, 1, s);

    Bytes block;
    put_field_bytes(block, 1, table);
    put_field_bytes(block, 2, group);
    if (opt.granularity != 100) put_field_varint(block, 17, static_cast<uint64_t>(opt.granularity));
    if (opt.lat_offset != 0) put_field_varint(block, 19, static_cast<uint64_t>(opt.lat_offset));
    if (opt.lon_offset != 0) put_field_varint(block, 20, static_cast<uint64_t>(opt.lon_offset));
    return block;
}

// "Compression" for the tests: every byte plus one. The scanner only ever
// calls the function it is given, so any reversible transform exercises it.
Bytes fake_deflate(const Bytes& raw)
{
    Bytes out(raw);
    for (char& c : out) c = static_cast<char>(c + 1);
    return out;
}

bool fake_inflate(const uint8_t* in, size_t in_len, size_t raw_size, std::vector<uint8_t>& out)
{
    if (in_len != raw_size) return false;
    out.resize(in_len);
    for (size_t i = 0; i < in_len; ++i) out[i] = static_cast<uint8_t>(in[i] - 1);
    return true;
}

enum class Packing { Raw, Zlib, Lzma };

// Wraps a block as one file entry: length, BlobHeader, Blob.
Bytes file_entry(const std::string& type, const Bytes& payload, Packing packing = Packing::Raw)
{
    Bytes blob;
    if (packing == Packing::Raw) {
        put_field_bytes(blob, 1, payload);
    } else if (packing == Packing::Zlib) {
        put_field_varint(blob, 2, payload.size());
        put_field_bytes(blob, 3, fake_deflate(payload));
    } else {
        put_field_varint(blob, 2, payload.size());
        put_field_bytes(blob, 4, payload);
    }
    Bytes header;
    put_field_bytes(header, 1, type);
    put_field_varint(header, 3, blob.size());

    Bytes out;
    const uint32_t n = static_cast<uint32_t>(header.size());
    out.push_back(static_cast<char>(n >> 24));
    out.push_back(static_cast<char>(n >> 16));
    out.push_back(static_cast<char>(n >> 8));
    out.push_back(static_cast<char>(n));
    out += header;
    out += blob;
    return out;
}

pf::ScanResult scan(const Bytes& file, std::vector<pf::Place>& places,
                    const pf::Progress& progress = nullptr)
{
    std::istringstream in(file, std::ios::binary);
    return pf::scan_places(in, fake_inflate, places, progress);
}

const std::vector<TestNode> kKenya = {
    {100, -1.2863890, 36.8172220, {{"place", "city"}, {"name", "Nairobi"}, {"population", "4397073"}}},
    {105, -1.2900000, 36.8200000, {}},
    {90, -4.0434770, 39.6682060, {{"name", "Mombasa"}, {"place", "city"}, {"name:en", "Mombasa"}}},
    {300, 0.5142770, 35.2697800, {{"place", "town"}, {"name", "Eldoret"}}},
    {301, 0.5200000, 35.2700000, {{"amenity", "cafe"}, {"name", "Java House"}}},
    {302, 0.5300000, 35.2800000, {{"place", "village"}}},
};

// ---- tests ---------------------------------------------------------------

void test_dense_nodes()
{
    std::printf("dense nodes\n");
    Bytes file = file_entry("OSMHeader", "ignored");
    file += file_entry("OSMData", primitive_block(kKenya));

    std::vector<pf::Place> places;
    const pf::ScanResult r = scan(file, places);
    CHECK(r.ok);
    CHECK(r.error.empty());
    CHECK(r.stats.blobs == 2);
    CHECK(r.stats.nodes == 6);
    CHECK(r.stats.places == 3);
    CHECK(r.stats.bytes == file.size());
    CHECK(places.size() == 3);
    if (places.size() != 3) return;

    CHECK(places[0].name == "Nairobi");
    CHECK(places[0].kind == "city");
    CHECK(places[0].id == 100);
    CHECK(near(places[0].lat, -1.2863890));
    CHECK(near(places[0].lon, 36.8172220));
    CHECK(places[0].name_en.empty());

    // The id goes down (delta coding with a negative step) and the tags come
    // in another order.
    CHECK(places[1].name == "Mombasa");
    CHECK(places[1].id == 90);
    CHECK(places[1].name_en == "Mombasa");
    CHECK(near(places[1].lat, -4.0434770));

    CHECK(places[2].name == "Eldoret");
    CHECK(places[2].kind == "town");
    CHECK(near(places[2].lon, 35.2697800));
}

void test_plain_nodes_and_offsets()
{
    std::printf("plain nodes, granularity and offsets\n");
    BlockOptions opt;
    opt.dense = false;
    opt.granularity = 1000;
    opt.lat_offset = 500;
    opt.lon_offset = 2000;
    const Bytes file = file_entry("OSMData", primitive_block(kKenya, opt));

    std::vector<pf::Place> places;
    const pf::ScanResult r = scan(file, places);
    CHECK(r.ok);
    CHECK(r.stats.nodes == 6);
    CHECK(places.size() == 3);
    if (places.size() != 3) return;
    // Granularity 1000 keeps six decimal places.
    CHECK(std::fabs(places[0].lat - -1.2863890) < 1e-6);
    CHECK(std::fabs(places[0].lon - 36.8172220) < 1e-6);
    CHECK(places[2].name == "Eldoret");

    BlockOptions dense_opt = opt;
    dense_opt.dense = true;
    std::vector<pf::Place> dense_places;
    CHECK(scan(file_entry("OSMData", primitive_block(kKenya, dense_opt)), dense_places).ok);
    CHECK(dense_places.size() == 3);
    if (dense_places.size() == 3) CHECK(std::fabs(dense_places[1].lat - -4.0434770) < 1e-6);
}

void test_compressed_blocks()
{
    std::printf("compressed blocks\n");
    const Bytes block = primitive_block(kKenya);
    std::vector<pf::Place> places;
    const pf::ScanResult r = scan(file_entry("OSMData", block, Packing::Zlib), places);
    CHECK(r.ok);
    CHECK(places.size() == 3);

    // A block whose stated size is wrong does not inflate.
    Bytes blob;
    put_field_varint(blob, 2, block.size() + 5);
    put_field_bytes(blob, 3, fake_deflate(block));
    Bytes header;
    put_field_bytes(header, 1, "OSMData");
    put_field_varint(header, 3, blob.size());
    Bytes file;
    file.push_back(0); file.push_back(0); file.push_back(0);
    file.push_back(static_cast<char>(header.size()));
    file += header + blob;
    std::vector<pf::Place> none;
    const pf::ScanResult bad = scan(file, none);
    CHECK(!bad.ok);
    CHECK(bad.error.find("does not inflate") != std::string::npos);
    CHECK(none.empty());

    // A compression other than zlib is reported, not guessed at.
    std::vector<pf::Place> none2;
    const pf::ScanResult lzma = scan(file_entry("OSMData", block, Packing::Lzma), none2);
    CHECK(!lzma.ok);
    CHECK(lzma.error.find("only zlib") != std::string::npos);

    // No inflate function at all.
    std::istringstream in(file_entry("OSMData", block, Packing::Zlib), std::ios::binary);
    std::vector<pf::Place> none3;
    CHECK(!pf::scan_places(in, nullptr, none3).ok);
}

void test_blocks_without_tags()
{
    std::printf("blocks without tags\n");
    const std::vector<TestNode> bare = {{1, 10.0, 20.0, {}}, {2, 10.5, 20.5, {}}};
    Bytes file = file_entry("OSMData", primitive_block(bare));
    file += file_entry("OSMData", primitive_block(kKenya), Packing::Zlib);
    std::vector<pf::Place> places;
    const pf::ScanResult r = scan(file, places);
    CHECK(r.ok);
    CHECK(r.stats.nodes == 8);
    CHECK(places.size() == 3);
}

void test_broken_files()
{
    std::printf("broken files\n");
    const Bytes good = file_entry("OSMData", primitive_block(kKenya));

    // Cut the file at every length: never a crash, never a false success
    // except at the two clean boundaries (empty file, whole file).
    for (size_t cut = 1; cut < good.size(); ++cut) {
        std::vector<pf::Place> places;
        const pf::ScanResult r = scan(good.substr(0, cut), places);
        CHECK(!r.ok);
        CHECK(!r.error.empty());
    }

    std::vector<pf::Place> places;
    CHECK(scan(Bytes(), places).ok); // an empty file has no places
    CHECK(places.empty());

    // A header length no real file has.
    Bytes huge("\x7f\xff\xff\xff", 4);
    huge += "abcdef";
    const pf::ScanResult r1 = scan(huge, places);
    CHECK(!r1.ok);
    CHECK(r1.error.find("not a map file") != std::string::npos);

    // A text file.
    const pf::ScanResult r2 = scan("<?xml version='1.0'?><osm></osm>", places);
    CHECK(!r2.ok);

    // A block that claims more data than the format allows.
    Bytes header;
    put_field_bytes(header, 1, "OSMData");
    put_field_varint(header, 3, 900ull * 1024 * 1024);
    Bytes big;
    big.push_back(0); big.push_back(0); big.push_back(0);
    big.push_back(static_cast<char>(header.size()));
    big += header;
    const pf::ScanResult r3 = scan(big, places);
    CHECK(!r3.ok);
    CHECK(r3.error.find("over the format's limit") != std::string::npos);

    // Flip every byte of the block in turn: corrupt data must never crash.
    for (size_t i = 0; i < good.size(); ++i) {
        Bytes damaged = good;
        damaged[i] = static_cast<char>(damaged[i] ^ 0xff);
        std::vector<pf::Place> any;
        scan(damaged, any);
    }
    CHECK(places.empty());
}

void test_progress_and_cancel()
{
    std::printf("progress and cancel\n");
    Bytes file;
    for (int i = 0; i < 5; ++i) file += file_entry("OSMData", primitive_block(kKenya));

    int calls = 0;
    std::vector<pf::Place> places;
    const pf::ScanResult all = scan(file, places, [&calls](const pf::ScanStats&) {
        ++calls;
        return true;
    });
    CHECK(all.ok);
    CHECK(calls == 5);
    CHECK(places.size() == 15);

    std::vector<pf::Place> some;
    const pf::ScanResult stopped = scan(file, some, [](const pf::ScanStats& s) { return s.blobs < 2; });
    CHECK(!stopped.ok);
    CHECK(stopped.cancelled);
    CHECK(stopped.error.empty());
    CHECK(some.size() == 6);
}

void test_search()
{
    std::printf("search\n");
    std::vector<pf::Place> places;
    auto add = [&places](int64_t id, const char* name, const char* kind, const char* en = "") {
        pf::Place p;
        p.id = id;
        p.name = name;
        p.kind = kind;
        p.name_en = en;
        places.push_back(p);
    };
    add(1, "Port Victoria", "village");
    add(2, "Victoria", "hamlet");
    add(3, "Victoria Falls", "town");
    add(4, "Lake Victoria Estate", "suburb");
    add(5, "Nairobi", "city");
    add(6, "Invictoria", "town");
    add(7, "\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0", "city", "Moscow");
    add(8, "Victoria", "city");

    auto names = [](const std::vector<const pf::Place*>& hits) {
        std::string s;
        for (const pf::Place* p : hits) s += p->name + "/" + p->kind + ";";
        return s;
    };

    // Exact names first (the city before the hamlet), then names that start
    // with it, then a word that starts with it, then anywhere inside.
    CHECK(names(pf::search(places, "victoria", 10))
          == "Victoria/city;Victoria/hamlet;Victoria Falls/town;Lake Victoria Estate/suburb;"
             "Port Victoria/village;Invictoria/town;");
    CHECK(pf::search(places, "  VICTORIA ", 10).size() == 6);
    CHECK(pf::search(places, "victoria", 2).size() == 2);
    CHECK(pf::search(places, "", 10).empty());
    CHECK(pf::search(places, "   ", 10).empty());
    CHECK(pf::search(places, "victoria", 0).empty());
    CHECK(pf::search(places, "zzz", 10).empty());

    // The English name finds a place whose own name is in another script,
    // and the name in its own script is found as written.
    const auto moscow = pf::search(places, "mosc", 10);
    CHECK(moscow.size() == 1);
    if (moscow.size() == 1) CHECK(moscow[0]->id == 7);
    CHECK(pf::search(places, "\xd0\x9c\xd0\xbe\xd1\x81", 10).size() == 1);

    CHECK(pf::kind_rank("city") < pf::kind_rank("town"));
    CHECK(pf::kind_rank("town") < pf::kind_rank("village"));
    CHECK(pf::kind_rank("something-new") > pf::kind_rank("locality"));
}

} // namespace

int main()
{
    test_dense_nodes();
    test_plain_nodes_and_offsets();
    test_compressed_blocks();
    test_blocks_without_tags();
    test_broken_files();
    test_progress_and_cancel();
    test_search();
    if (g_failed != 0) {
        std::printf("%d check(s) failed\n", g_failed);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
